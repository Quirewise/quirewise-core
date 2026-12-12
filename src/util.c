#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/base.h"
#include "internal.h"

int qw_grow_array(QwArena *arena, void **items, size_t *capacity,
                  size_t item_size, size_t needed) {
    void *grown;
    size_t new_capacity;

    if (arena == NULL || items == NULL || capacity == NULL || item_size == 0) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (needed <= *capacity) {
        return QW_STATUS_OK;
    }
    if (getenv("QW_ARENA_TRACE") != NULL) {
        fprintf(stderr, "GROW item=%zu needed=%zu capacity=%zu\n", item_size,
                needed, *capacity);
    }
    new_capacity = *capacity ? *capacity : 8u;
    while (new_capacity < needed) {
        if (new_capacity > ((size_t)-1) / 2u) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        new_capacity *= 2u;
    }
    grown = qw_arena_alloc(arena, new_capacity * item_size, sizeof(void *));
    if (grown == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    if (*items != NULL && *capacity > 0) {
        memcpy(grown, *items, *capacity * item_size);
    } else if (*items != NULL) {
        memcpy(grown, *items, *capacity * item_size);
    }
    *items = grown;
    *capacity = new_capacity;
    return QW_STATUS_OK;
}

int qw_string_equal(const char *a, const char *b) {
    if (a == NULL || b == NULL) {
        return a == b;
    }
    return strcmp(a, b) == 0;
}

static int qw_lower(int c) {
    if (c >= 'A' && c <= 'Z') {
        return c - 'A' + 'a';
    }
    return c;
}

int qw_string_equal_nocase(const char *a, const char *b) {
    if (a == NULL || b == NULL) {
        return a == b;
    }
    while (*a != '\0' && *b != '\0') {
        if (qw_lower((unsigned char)*a) != qw_lower((unsigned char)*b)) {
            return 0;
        }
        a++;
        b++;
    }
    return *a == *b;
}

char *qw_format_double(QwArena *arena, double value) {
    char buffer[64];
    size_t length;

    if (!(value == value) || value > 1e17 || value < -1e17) {
        /* NaN and out of range values are written as zero: the IR never emits
         * NaN, infinity or unbounded exponents. */
        value = 0.0;
    }
    snprintf(buffer, sizeof(buffer), "%.6f", value);
    length = strlen(buffer);
    if (strchr(buffer, '.') != NULL) {
        while (length > 1 && buffer[length - 1] == '0') {
            buffer[--length] = '\0';
        }
        if (length > 1 && buffer[length - 1] == '.') {
            buffer[--length] = '\0';
        }
    }
    if (strcmp(buffer, "-0") == 0) {
        strcpy(buffer, "0");
    }
    return qw_arena_strdup(arena, buffer);
}

const char *qw_skip_ws(const char *p, const char *end) {
    while (p < end) {
        unsigned char c = (unsigned char)*p;
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            p++;
            continue;
        }
        break;
    }
    return p;
}

char *qw_trim_utf8_bom_dup(QwArena *arena, const char *data, size_t size,
                           size_t *out_size) {
    size_t offset = 0;
    if (size >= 3u && (unsigned char)data[0] == 0xEFu &&
        (unsigned char)data[1] == 0xBBu && (unsigned char)data[2] == 0xBFu) {
        offset = 3u;
    }
    if (out_size != NULL) {
        *out_size = size - offset;
    }
    if (arena == NULL) {
        return NULL;
    }
    return qw_arena_strndup(arena, data + offset, size - offset);
}
