/* Base64 for embedded image payloads in the IR JSON. */

#include <string.h>

#include "quirewise/core/base.h"
#include "internal.h"

static const char qw_base64_alphabet[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

int qw_base64_encode_append(QwBuffer *out, const void *data, size_t size) {
    const unsigned char *bytes = (const unsigned char *)data;
    size_t i;
    int status;

    for (i = 0; i + 2u < size; i += 3u) {
        uint32_t triple = ((uint32_t)bytes[i] << 16) | ((uint32_t)bytes[i + 1] << 8) |
                          (uint32_t)bytes[i + 2];
        char chunk[4];
        chunk[0] = qw_base64_alphabet[(triple >> 18) & 0x3Fu];
        chunk[1] = qw_base64_alphabet[(triple >> 12) & 0x3Fu];
        chunk[2] = qw_base64_alphabet[(triple >> 6) & 0x3Fu];
        chunk[3] = qw_base64_alphabet[triple & 0x3Fu];
        status = qw_buffer_append(out, chunk, 4);
        if (status != QW_STATUS_OK) {
            return status;
        }
    }
    if (i < size) {
        uint32_t triple = (uint32_t)bytes[i] << 16;
        char chunk[4];
        size_t remaining = size - i;
        if (remaining > 1u) {
            triple |= (uint32_t)bytes[i + 1] << 8;
        }
        chunk[0] = qw_base64_alphabet[(triple >> 18) & 0x3Fu];
        chunk[1] = qw_base64_alphabet[(triple >> 12) & 0x3Fu];
        chunk[2] = remaining > 1u ? qw_base64_alphabet[(triple >> 6) & 0x3Fu] : '=';
        chunk[3] = '=';
        status = qw_buffer_append(out, chunk, 4);
        if (status != QW_STATUS_OK) {
            return status;
        }
    }
    return QW_STATUS_OK;
}

static int qw_base64_value(int c) {
    if (c >= 'A' && c <= 'Z') {
        return c - 'A';
    }
    if (c >= 'a' && c <= 'z') {
        return c - 'a' + 26;
    }
    if (c >= '0' && c <= '9') {
        return c - '0' + 52;
    }
    if (c == '+') {
        return 62;
    }
    if (c == '/') {
        return 63;
    }
    return -1;
}

int qw_base64_decode(QwArena *arena, const char *text, size_t length,
                     uint8_t **out, size_t *out_size) {
    size_t max_bytes;
    uint8_t *bytes;
    size_t produced = 0;
    uint32_t accumulator = 0;
    int bits = 0;
    size_t i;

    if (arena == NULL || out == NULL || out_size == NULL ||
        (text == NULL && length > 0)) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out = NULL;
    *out_size = 0;
    max_bytes = (length / 4u + 1u) * 3u;
    bytes = (uint8_t *)qw_arena_alloc(arena, max_bytes ? max_bytes : 1u, 1);
    if (bytes == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    for (i = 0; i < length; i++) {
        int value;
        unsigned char c = (unsigned char)text[i];
        if (c == '=' || c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            continue;
        }
        value = qw_base64_value(c);
        if (value < 0) {
            return QW_STATUS_ERR_FORMAT;
        }
        accumulator = (accumulator << 6) | (uint32_t)value;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            bytes[produced++] = (uint8_t)((accumulator >> bits) & 0xFFu);
        }
    }
    *out = bytes;
    *out_size = produced;
    return QW_STATUS_OK;
}
