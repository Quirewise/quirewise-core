#include <string.h>

#include "quirewise/core/zip_write.h"

/* --------------------------------------------------------------- model --- */

typedef struct QwZipWriteEntry {
    const char *name;
    const void *data;
    size_t size;
    uint32_t crc;
    uint32_t offset;
} QwZipWriteEntry;

struct QwZipWriter {
    QwArena *arena;
    QwZipWriteEntry *entries;
    size_t count;
};

/* --------------------------------------------------------------- crc32 --- */

static uint32_t qw_zip_crc32(const unsigned char *data, size_t size) {
    uint32_t crc = 0xFFFFFFFFu;
    size_t i;
    for (i = 0; i < size; i++) {
        unsigned int bit;
        crc ^= data[i];
        for (bit = 0; bit < 8u; bit++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return crc ^ 0xFFFFFFFFu;
}

/* -------------------------------------------------------------- output --- */

static int qw_zip_put_u16(QwBuffer *out, uint16_t value) {
    unsigned char bytes[2];
    bytes[0] = (unsigned char)(value & 0xFFu);
    bytes[1] = (unsigned char)((value >> 8) & 0xFFu);
    return qw_buffer_append(out, bytes, sizeof(bytes));
}

static int qw_zip_put_u32(QwBuffer *out, uint32_t value) {
    unsigned char bytes[4];
    bytes[0] = (unsigned char)(value & 0xFFu);
    bytes[1] = (unsigned char)((value >> 8) & 0xFFu);
    bytes[2] = (unsigned char)((value >> 16) & 0xFFu);
    bytes[3] = (unsigned char)((value >> 24) & 0xFFu);
    return qw_buffer_append(out, bytes, sizeof(bytes));
}

/* --------------------------------------------------------------- build --- */

QwZipWriter *qw_zip_writer_create(QwArena *arena) {
    QwZipWriter *writer;
    if (arena == NULL) {
        return NULL;
    }
    writer = (QwZipWriter *)qw_arena_alloc(
        arena, sizeof(QwZipWriter), sizeof(void *));
    if (writer == NULL) {
        return NULL;
    }
    memset(writer, 0, sizeof(*writer));
    writer->arena = arena;
    return writer;
}

QwStatus qw_zip_writer_add(QwZipWriter *writer, const char *name,
                             const void *data, size_t size) {
    QwZipWriteEntry *grown;
    if (writer == NULL || name == NULL || (data == NULL && size > 0)) {
        return QW_STATUS_ERR_INTERNAL;
    }
    grown = (QwZipWriteEntry *)qw_arena_alloc(
        writer->arena, (writer->count + 1u) * sizeof(QwZipWriteEntry),
        sizeof(void *));
    if (grown == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    if (writer->entries != NULL && writer->count > 0) {
        memcpy(grown, writer->entries,
               writer->count * sizeof(QwZipWriteEntry));
    }
    grown[writer->count].name = qw_arena_strdup(writer->arena, name);
    grown[writer->count].data = data;
    grown[writer->count].size = size;
    grown[writer->count].crc =
        qw_zip_crc32((const unsigned char *)data, size);
    grown[writer->count].offset = 0;
    writer->entries = grown;
    writer->count++;
    return QW_STATUS_OK;
}

QwStatus qw_zip_writer_finish(QwZipWriter *writer, QwBuffer *out) {
    size_t i;
    uint32_t central_offset;
    uint32_t central_size = 0;
    if (writer == NULL || out == NULL) {
        return QW_STATUS_ERR_INTERNAL;
    }
    /* Local file headers + stored data. */
    for (i = 0; i < writer->count; i++) {
        QwZipWriteEntry *entry = &writer->entries[i];
        size_t name_length = strlen(entry->name);
        entry->offset = (uint32_t)out->size;
        if (name_length > 0xFFFFu) {
            return QW_STATUS_ERR_RESOURCE_LIMIT;
        }
        if (qw_zip_put_u32(out, 0x04034b50u) != QW_STATUS_OK ||
            qw_zip_put_u16(out, 20) != QW_STATUS_OK || /* version needed */
            qw_zip_put_u16(out, 0) != QW_STATUS_OK ||  /* flags */
            qw_zip_put_u16(out, 0) != QW_STATUS_OK ||  /* method: stored */
            qw_zip_put_u16(out, 0) != QW_STATUS_OK ||  /* mod time 00:00 */
            qw_zip_put_u16(out, 0x0021u) != QW_STATUS_OK || /* 1980-01-01 */
            qw_zip_put_u32(out, entry->crc) != QW_STATUS_OK ||
            qw_zip_put_u32(out, (uint32_t)entry->size) != QW_STATUS_OK ||
            qw_zip_put_u32(out, (uint32_t)entry->size) != QW_STATUS_OK ||
            qw_zip_put_u16(out, (uint16_t)name_length) != QW_STATUS_OK ||
            qw_zip_put_u16(out, 0) != QW_STATUS_OK || /* extra length */
            qw_buffer_append(out, entry->name, name_length) != QW_STATUS_OK) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        if (entry->size > 0 &&
            qw_buffer_append(out, entry->data, entry->size) != QW_STATUS_OK) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
    }
    /* Central directory. */
    central_offset = (uint32_t)out->size;
    for (i = 0; i < writer->count; i++) {
        const QwZipWriteEntry *entry = &writer->entries[i];
        size_t name_length = strlen(entry->name);
        if (qw_zip_put_u32(out, 0x02014b50u) != QW_STATUS_OK ||
            qw_zip_put_u16(out, 20) != QW_STATUS_OK || /* version made by */
            qw_zip_put_u16(out, 20) != QW_STATUS_OK || /* version needed */
            qw_zip_put_u16(out, 0) != QW_STATUS_OK ||  /* flags */
            qw_zip_put_u16(out, 0) != QW_STATUS_OK ||  /* method */
            qw_zip_put_u16(out, 0) != QW_STATUS_OK ||  /* time */
            qw_zip_put_u16(out, 0x0021u) != QW_STATUS_OK ||
            qw_zip_put_u32(out, entry->crc) != QW_STATUS_OK ||
            qw_zip_put_u32(out, (uint32_t)entry->size) != QW_STATUS_OK ||
            qw_zip_put_u32(out, (uint32_t)entry->size) != QW_STATUS_OK ||
            qw_zip_put_u16(out, (uint16_t)name_length) != QW_STATUS_OK ||
            qw_zip_put_u16(out, 0) != QW_STATUS_OK || /* extra */
            qw_zip_put_u16(out, 0) != QW_STATUS_OK || /* comment */
            qw_zip_put_u16(out, 0) != QW_STATUS_OK || /* disk */
            qw_zip_put_u16(out, 0) != QW_STATUS_OK || /* internal attrs */
            qw_zip_put_u32(out, 0) != QW_STATUS_OK || /* external attrs */
            qw_zip_put_u32(out, entry->offset) != QW_STATUS_OK ||
            qw_buffer_append(out, entry->name, name_length) != QW_STATUS_OK) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
    }
    central_size = (uint32_t)(out->size - central_offset);
    if (writer->count > 0xFFFFu) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    if (qw_zip_put_u32(out, 0x06054b50u) != QW_STATUS_OK ||
        qw_zip_put_u16(out, 0) != QW_STATUS_OK ||
        qw_zip_put_u16(out, 0) != QW_STATUS_OK ||
        qw_zip_put_u16(out, (uint16_t)writer->count) != QW_STATUS_OK ||
        qw_zip_put_u16(out, (uint16_t)writer->count) != QW_STATUS_OK ||
        qw_zip_put_u32(out, central_size) != QW_STATUS_OK ||
        qw_zip_put_u32(out, central_offset) != QW_STATUS_OK ||
        qw_zip_put_u16(out, 0) != QW_STATUS_OK) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    return QW_STATUS_OK;
}
