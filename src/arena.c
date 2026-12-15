#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#if defined(_WIN32)
#include <windows.h>
#endif
#if defined(_MSC_VER)
#include <intrin.h>
#endif
#include <string.h>

#include "quirewise/core/base.h"
#include "internal.h"

#define QW_ARENA_ALIGN (sizeof(void *) * 2u)
#define QW_ARENA_DEFAULT_BLOCK 4096u

/* Best-effort return address for the QW_ARENA_TRACE diagnostic. MSVC has no
 * __builtin_return_address; _ReturnAddress() is its intrinsic. Compilers with
 * neither intrinsic report zero, so the diagnostic never becomes a link-time
 * dependency in a consumer build. */
#if defined(_MSC_VER)
#define QW_ARENA_RETURN_ADDRESS() ((uintptr_t)_ReturnAddress())
#elif defined(__GNUC__) || defined(__clang__)
#define QW_ARENA_RETURN_ADDRESS() ((uintptr_t)__builtin_return_address(0))
#else
#define QW_ARENA_RETURN_ADDRESS() ((uintptr_t)0u)
#endif

static size_t qw_align_up(size_t value, size_t alignment) {
    if (alignment == 0) {
        alignment = QW_ARENA_ALIGN;
    }
    return (value + alignment - 1u) & ~(alignment - 1u);
}

QwArena *qw_arena_create(size_t block_size) {
    QwArena *arena = (QwArena *)calloc(1, sizeof(QwArena));
    if (arena == NULL) {
        return NULL;
    }
    if (block_size < 256u) {
        block_size = QW_ARENA_DEFAULT_BLOCK;
    }
    arena->block_size = block_size;
    return arena;
}

void qw_arena_destroy(QwArena *arena) {
    QwArenaBlock *block;
    if (arena == NULL) {
        return;
    }
    if (getenv("QW_ARENA_STATS") != NULL) {
        size_t blocks = 0u;
        size_t bytes = 0u;
        for (block = arena->head; block != NULL; block = block->next) {
            ++blocks;
            bytes += block->capacity;
        }
        fprintf(stderr,
                "ARENA blocks=%zu bytes=%zu big=%zu bigbytes=%zu huge=%zu "
                "hugebytes=%zu\n",
                blocks, bytes, arena->big_count, arena->big_bytes,
                arena->huge_count, arena->huge_bytes);
    }
    block = arena->head;
    while (block != NULL) {
        QwArenaBlock *next = block->next;
        free(block);
        block = next;
    }
    free(arena);
}

static QwArenaBlock *qw_arena_new_block(QwArena *arena, size_t capacity) {
    QwArenaBlock *block;
    size_t header = offsetof(QwArenaBlock, data);
    if (capacity < arena->block_size) {
        capacity = arena->block_size;
    }
    block = (QwArenaBlock *)malloc(header + capacity);
    if (block == NULL) {
        return NULL;
    }
    block->next = arena->head;
    block->used = 0;
    block->capacity = capacity;
    arena->head = block;
    arena->bytes += capacity;
    return block;
}

void *qw_arena_alloc(QwArena *arena, size_t size, size_t alignment) {
    if (arena != NULL) {
        if (size >= 32768u) {
            static int trace_budget = 4000;
            arena->big_count++;
            arena->big_bytes += size;
            if (trace_budget > 0 && getenv("QW_ARENA_TRACE") != NULL) {
                --trace_budget;
                {
                    uintptr_t caller = QW_ARENA_RETURN_ADDRESS();
#if defined(_WIN32)
                    uintptr_t base =
                        (uintptr_t)GetModuleHandleA(NULL);
                    fprintf(stderr, "ARENA_TRACE size=%zu off=0x%llx\n", size,
                            (unsigned long long)((base != 0u && caller >= base)
                                                     ? caller - base
                                                     : 0u));
#else
                    fprintf(stderr, "ARENA_TRACE size=%zu caller=%p\n", size,
                            (void *)caller);
#endif
                }
            }
        }
        if (size >= 1048576u) {
            arena->huge_count++;
            arena->huge_bytes += size;
        }
    }
    QwArenaBlock *block;
    size_t offset;
    unsigned char *base;

    if (arena == NULL) {
        return NULL;
    }
    if (size == 0) {
        size = 1;
    }
    if (alignment < QW_ARENA_ALIGN) {
        alignment = QW_ARENA_ALIGN;
    }
    if ((alignment & (alignment - 1u)) != 0) {
        alignment = QW_ARENA_ALIGN;
    }

    /* Only the newest block is a bump target. Scanning every older block makes
     * large documents quadratic once many blocks exist; unused tail space in an
     * older block is intentionally abandoned. */
    block = arena->head;
    if (block != NULL) {
        base = block->data;
        offset = qw_align_up(
                     (size_t)(base - (unsigned char *)block) + block->used,
                     alignment) -
                 (size_t)(base - (unsigned char *)block);
        if (offset + size <= block->capacity) {
            block->used = offset + size;
            return base + offset;
        }
    }

    block = qw_arena_new_block(arena, size + alignment);
    if (block == NULL) {
        return NULL;
    }
    base = block->data;
    offset = qw_align_up((size_t)(base - (unsigned char *)block), alignment) -
             (size_t)(base - (unsigned char *)block);
    block->used = offset + size;
    return base + offset;
}

void *qw_arena_zalloc(QwArena *arena, size_t size, size_t alignment) {
    void *memory = qw_arena_alloc(arena, size, alignment);
    if (memory != NULL) {
        memset(memory, 0, size);
    }
    return memory;
}

char *qw_arena_strndup(QwArena *arena, const char *text, size_t length) {
    char *copy;
    if (text == NULL) {
        return NULL;
    }
    copy = (char *)qw_arena_alloc(arena, length + 1u, 1);
    if (copy == NULL) {
        return NULL;
    }
    if (length > 0) {
        memcpy(copy, text, length);
    }
    copy[length] = '\0';
    return copy;
}

char *qw_arena_strdup(QwArena *arena, const char *text) {
    if (text == NULL) {
        return NULL;
    }
    return qw_arena_strndup(arena, text, strlen(text));
}

char *qw_arena_printf(QwArena *arena, const char *format, ...) {
    va_list args;
    va_list copy;
    int needed;
    char *out;

    if (format == NULL) {
        return NULL;
    }
    va_start(args, format);
    va_copy(copy, args);
    needed = vsnprintf(NULL, 0, format, copy);
    va_end(copy);
    if (needed < 0) {
        va_end(args);
        return NULL;
    }
    out = (char *)qw_arena_alloc(arena, (size_t)needed + 1u, 1);
    if (out != NULL) {
        vsnprintf(out, (size_t)needed + 1u, format, args);
    }
    va_end(args);
    return out;
}

size_t qw_arena_bytes(const QwArena *arena) {
    if (arena == NULL) {
        return 0;
    }
    return arena->bytes;
}

/* ------------------------------------------------------------- buffer ---- */

void qw_buffer_init(QwBuffer *buffer) {
    if (buffer != NULL) {
        buffer->data = NULL;
        buffer->size = 0;
        buffer->capacity = 0;
    }
}

void qw_buffer_free(QwBuffer *buffer) {
    if (buffer == NULL) {
        return;
    }
    free(buffer->data);
    buffer->data = NULL;
    buffer->size = 0;
    buffer->capacity = 0;
}

QwStatus qw_buffer_reserve(QwBuffer *buffer, size_t extra) {
    size_t needed;
    size_t capacity;
    uint8_t *data;

    if (buffer == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    needed = buffer->size + extra + 1u; /* keep room for a terminator */
    if (needed < buffer->size) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    if (needed <= buffer->capacity) {
        return QW_STATUS_OK;
    }
    capacity = buffer->capacity ? buffer->capacity : 64u;
    while (capacity < needed) {
        if (capacity > ((size_t)-1) / 2u) {
            capacity = needed;
            break;
        }
        capacity *= 2u;
    }
    data = (uint8_t *)realloc(buffer->data, capacity);
    if (data == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    buffer->data = data;
    buffer->capacity = capacity;
    return QW_STATUS_OK;
}

QwStatus qw_buffer_append(QwBuffer *buffer, const void *data, size_t size) {
    int status;
    if (buffer == NULL || (data == NULL && size > 0)) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    status = qw_buffer_reserve(buffer, size);
    if (status != QW_STATUS_OK) {
        return status;
    }
    if (size > 0) {
        memcpy(buffer->data + buffer->size, data, size);
    }
    buffer->size += size;
    buffer->data[buffer->size] = '\0';
    return QW_STATUS_OK;
}

QwStatus qw_buffer_append_cstr(QwBuffer *buffer, const char *text) {
    if (text == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    return qw_buffer_append(buffer, text, strlen(text));
}

QwStatus qw_buffer_append_byte(QwBuffer *buffer, uint8_t byte) {
    return qw_buffer_append(buffer, &byte, 1u);
}

QwStatus qw_buffer_appendf(QwBuffer *buffer, const char *format, ...) {
    va_list args;
    va_list copy;
    int needed;
    int status;

    if (buffer == NULL || format == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    va_start(args, format);
    va_copy(copy, args);
    needed = vsnprintf(NULL, 0, format, copy);
    va_end(copy);
    if (needed < 0) {
        va_end(args);
        return QW_STATUS_ERR_INTERNAL;
    }
    status = qw_buffer_reserve(buffer, (size_t)needed);
    if (status != QW_STATUS_OK) {
        va_end(args);
        return status;
    }
    vsnprintf((char *)buffer->data + buffer->size, (size_t)needed + 1u, format, args);
    va_end(args);
    buffer->size += (size_t)needed;
    return QW_STATUS_OK;
}

QwStatus qw_buffer_terminate(QwBuffer *buffer) {
    int status;
    if (buffer == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    status = qw_buffer_reserve(buffer, 0);
    if (status != QW_STATUS_OK) {
        return status;
    }
    buffer->data[buffer->size] = '\0';
    return QW_STATUS_OK;
}
