#include <stdint.h>
#include <string.h>

#include "quirewise/core/flate.h"
#include "quirewise/core/zip.h"

/*
 * ZIP container reader for the core container utilities.
 *
 * Scope: single-disk, non-ZIP64 archives whose entries are either stored (0)
 * or deflated (8). The reader is deliberately strict: the end of central
 * directory record is located from the tail of the input, then every offset
 * and length taken from the metadata is validated against the caller's buffer
 * before it is dereferenced, so malformed packages fail cleanly instead of
 * reading outside the input. Metadata is arena owned; the archive handle and
 * the entries keep pointing into the caller's buffer, which must outlive them.
 *
 * Names are copied byte for byte. ZIP general purpose flag bit 11 marks UTF-8
 * names, but Office part names are ASCII, so no transcoding is performed and
 * the stored bytes are already the name the caller must use with find().
 */

#define QW_ZIP_EOCD_SIGNATURE ((uint32_t)0x06054b50u)
#define QW_ZIP_ZIP64_LOCATOR_SIGNATURE ((uint32_t)0x07064b50u)
#define QW_ZIP_CENTRAL_SIGNATURE ((uint32_t)0x02014b50u)
#define QW_ZIP_LOCAL_SIGNATURE ((uint32_t)0x04034b50u)

#define QW_ZIP_EOCD_SIZE ((size_t)22u)
#define QW_ZIP_EOCD_MAX_COMMENT ((size_t)65535u)
#define QW_ZIP_EOCD_SCAN_LIMIT (QW_ZIP_EOCD_SIZE + QW_ZIP_EOCD_MAX_COMMENT)
#define QW_ZIP_ZIP64_LOCATOR_SIZE ((size_t)20u)
#define QW_ZIP_CENTRAL_SIZE ((size_t)46u)
#define QW_ZIP_LOCAL_SIZE ((size_t)30u)

#define QW_ZIP_MAX_ENTRIES ((size_t)4096u)
#define QW_ZIP_MAX_NAME ((size_t)1024u)
#define QW_ZIP_DEFAULT_MAX_UNCOMPRESSED ((uint64_t)512u * 1024u * 1024u)
#define QW_ZIP_INFLATE_SLACK ((size_t)64u * 1024u)

#define QW_ZIP_SENTINEL16 ((uint16_t)0xFFFFu)
#define QW_ZIP_SENTINEL32 ((uint32_t)0xFFFFFFFFu)
#define QW_ZIP_FLAG_ENCRYPTED ((uint16_t)0x0001u)
#define QW_ZIP_METHOD_STORED ((uint16_t)0u)
#define QW_ZIP_METHOD_DEFLATE ((uint16_t)8u)

struct QwZip {
    const uint8_t *data;      /* caller owned archive bytes */
    size_t size;              /* archive size in bytes */
    size_t count;             /* number of central directory entries */
    QwZipEntry *entries; /* arena owned, count elements */
    uint32_t *crcs;           /* arena owned, one CRC-32 per entry */
    uint64_t budget;          /* effective uncompressed byte budget */
    uint64_t max_inflate_ratio; /* maximum expanded/compressed ratio */
};

/* ------------------------------------------------------------ reading ---- */

static uint16_t qw_zip_read_u16(const uint8_t *data) {
    return (uint16_t)((uint16_t)data[0] | (uint16_t)((uint16_t)data[1] << 8));
}

static uint32_t qw_zip_read_u32(const uint8_t *data) {
    return (uint32_t)data[0] | ((uint32_t)data[1] << 8) |
           ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24);
}

/* ------------------------------------------------------------- errors ---- */

static int qw_zip_report(QwError *error, QwStatus status, const char *code,
                         const char *message) {
    qw_error_set(error, status, code, message);
    return (int)status;
}

/* --------------------------------------------------------------- EOCD ---- */

/*
 * Finds the last End Of Central Directory record inside the final 65,557
 * bytes. A record is a candidate when the signature matches and its comment
 * length does not run past the end of the input; the last such candidate wins.
 */
static int qw_zip_locate_eocd(const uint8_t *data, size_t size,
                              size_t *eocd_offset) {
    size_t offset;
    size_t earliest;

    if (data == NULL || eocd_offset == NULL || size < QW_ZIP_EOCD_SIZE) {
        return 0;
    }
    earliest = size > QW_ZIP_EOCD_SCAN_LIMIT ? size - QW_ZIP_EOCD_SCAN_LIMIT : 0u;
    offset = size - QW_ZIP_EOCD_SIZE;
    for (;;) {
        if (qw_zip_read_u32(data + offset) == QW_ZIP_EOCD_SIGNATURE) {
            size_t comment_length =
                (size_t)qw_zip_read_u16(data + offset + 20u);
            if (comment_length <= size - offset - QW_ZIP_EOCD_SIZE) {
                *eocd_offset = offset;
                return 1;
            }
        }
        if (offset == earliest) {
            break;
        }
        offset--;
    }
    return 0;
}

/* ------------------------------------------------------------ CRC-32 ----- */

/* Standard ZIP CRC-32; the table is built locally so the reader has no globals. */
static uint32_t qw_zip_crc32(const uint8_t *data, size_t size) {
    uint32_t table[256];
    uint32_t crc = (uint32_t)0xFFFFFFFFu;
    size_t i;

    for (i = 0; i < 256u; i++) {
        uint32_t value = (uint32_t)i;
        unsigned bit;
        for (bit = 0; bit < 8u; bit++) {
            value = (value & 1u) != 0u ? (value >> 1) ^ (uint32_t)0xEDB88320u
                                       : value >> 1;
        }
        table[i] = value;
    }
    for (i = 0; i < size; i++) {
        crc = (crc >> 8) ^ table[(crc ^ (uint32_t)data[i]) & 0xFFu];
    }
    return crc ^ (uint32_t)0xFFFFFFFFu;
}

/* -------------------------------------------------------------- entry ----- */

static int qw_zip_entry_index(const QwZip *zip,
                              const QwZipEntry *entry, size_t *index) {
    uintptr_t base;
    uintptr_t candidate;
    size_t offset;

    if (zip == NULL || entry == NULL || zip->entries == NULL ||
        zip->count == 0u) {
        return 0;
    }
    base = (uintptr_t)zip->entries;
    candidate = (uintptr_t)entry;
    if (candidate < base) {
        return 0;
    }
    offset = (size_t)(candidate - base);
    if (offset % sizeof(*zip->entries) != 0u) {
        return 0;
    }
    offset /= sizeof(*zip->entries);
    if (offset >= zip->count) {
        return 0;
    }
    *index = offset;
    return 1;
}

/* --------------------------------------------------------------- open ----- */

QwZip *qw_zip_open(QwArena *arena, const uint8_t *data, size_t size,
                                const QwLimits *limits, QwError *error) {
    QwZip *zip;
    const uint8_t *eocd;
    size_t eocd_offset = 0;
    size_t cursor;
    size_t directory_end;
    size_t entry_count;
    size_t i;
    uint16_t disk_number;
    uint16_t directory_disk;
    uint16_t entries_on_disk;
    uint16_t entries_total;
    uint32_t directory_size;
    uint32_t directory_offset;
    uint64_t uncompressed_total = 0;
    uint64_t budget = QW_ZIP_DEFAULT_MAX_UNCOMPRESSED;

    if (error != NULL) {
        qw_error_clear(error);
    }
    if (arena == NULL || data == NULL) {
        qw_zip_report(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                      "office/zip_argument",
                      "an arena and the archive bytes are required");
        return NULL;
    }
    if (!qw_zip_locate_eocd(data, size, &eocd_offset)) {
        qw_zip_report(error, QW_STATUS_ERR_FORMAT, "office/zip_truncated",
                      "the ZIP end of central directory record was not found");
        return NULL;
    }

    eocd = data + eocd_offset;
    disk_number = qw_zip_read_u16(eocd + 4u);
    directory_disk = qw_zip_read_u16(eocd + 6u);
    entries_on_disk = qw_zip_read_u16(eocd + 8u);
    entries_total = qw_zip_read_u16(eocd + 10u);
    directory_size = qw_zip_read_u32(eocd + 12u);
    directory_offset = qw_zip_read_u32(eocd + 16u);

    /* ZIP64 either announces itself with a locator or with sentinel fields. */
    if (disk_number == QW_ZIP_SENTINEL16 ||
        directory_disk == QW_ZIP_SENTINEL16 ||
        entries_on_disk == QW_ZIP_SENTINEL16 ||
        entries_total == QW_ZIP_SENTINEL16 ||
        directory_size == QW_ZIP_SENTINEL32 ||
        directory_offset == QW_ZIP_SENTINEL32 ||
        (eocd_offset >= QW_ZIP_ZIP64_LOCATOR_SIZE &&
         qw_zip_read_u32(data + eocd_offset - QW_ZIP_ZIP64_LOCATOR_SIZE) ==
             QW_ZIP_ZIP64_LOCATOR_SIGNATURE)) {
        qw_zip_report(error, QW_STATUS_ERR_UNSUPPORTED, "office/zip64",
                      "ZIP64 archives are not supported");
        return NULL;
    }
    if (disk_number != 0u || directory_disk != 0u) {
        qw_zip_report(error, QW_STATUS_ERR_FORMAT, "office/zip_multidisk",
                      "multi-disk ZIP archives are not supported");
        return NULL;
    }
    if (entries_on_disk != entries_total) {
        qw_zip_report(error, QW_STATUS_ERR_FORMAT, "office/zip_directory",
                      "the central directory entry counts disagree");
        return NULL;
    }
    if ((size_t)directory_offset > eocd_offset ||
        (size_t)directory_size > eocd_offset - (size_t)directory_offset) {
        qw_zip_report(error, QW_STATUS_ERR_FORMAT, "office/zip_directory",
                      "the central directory lies outside the archive");
        return NULL;
    }

    if (limits != NULL && limits->max_memory != 0u &&
        limits->max_memory < budget) {
        budget = limits->max_memory;
    }
    entry_count = (size_t)entries_total;
    if (entry_count > QW_ZIP_MAX_ENTRIES) {
        qw_zip_report(error, QW_STATUS_ERR_RESOURCE_LIMIT, "office/zip_budget",
                      "the archive holds more entries than the budget allows");
        return NULL;
    }

    zip = (QwZip *)qw_arena_zalloc(arena, sizeof(*zip), sizeof(void *));
    if (zip == NULL) {
        qw_zip_report(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                      "office/zip_out_of_memory",
                      "cannot allocate the ZIP archive handle");
        return NULL;
    }
    zip->data = data;
    zip->size = size;
    zip->budget = budget;
    zip->max_inflate_ratio =
        limits != NULL && limits->max_inflate_ratio != 0
            ? limits->max_inflate_ratio
            : QW_DEFAULT_MAX_INFLATE_RATIO;
    if (entry_count > 0u) {
        zip->entries = (QwZipEntry *)qw_arena_zalloc(
            arena, entry_count * sizeof(*zip->entries), sizeof(void *));
        zip->crcs = (uint32_t *)qw_arena_zalloc(
            arena, entry_count * sizeof(*zip->crcs), sizeof(uint32_t));
        if (zip->entries == NULL || zip->crcs == NULL) {
            qw_zip_report(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "office/zip_out_of_memory",
                          "cannot allocate the ZIP entry table");
            return NULL;
        }
    }

    cursor = (size_t)directory_offset;
    directory_end = cursor + (size_t)directory_size;
    for (i = 0; i < entry_count; i++) {
        const uint8_t *header;
        const uint8_t *name;
        uint16_t name_length;
        uint16_t extra_length;
        uint16_t comment_length;
        uint32_t compressed_size;
        uint32_t uncompressed_size;
        uint32_t local_offset;
        size_t record_size;

        if (directory_end - cursor < QW_ZIP_CENTRAL_SIZE) {
            qw_zip_report(error, QW_STATUS_ERR_FORMAT, "office/zip_directory",
                          "the central directory is truncated");
            return NULL;
        }
        header = data + cursor;
        if (qw_zip_read_u32(header) != QW_ZIP_CENTRAL_SIGNATURE) {
            qw_zip_report(error, QW_STATUS_ERR_FORMAT, "office/zip_directory",
                          "invalid central directory record signature");
            return NULL;
        }
        name_length = qw_zip_read_u16(header + 28u);
        extra_length = qw_zip_read_u16(header + 30u);
        comment_length = qw_zip_read_u16(header + 32u);
        record_size = QW_ZIP_CENTRAL_SIZE + (size_t)name_length +
                      (size_t)extra_length + (size_t)comment_length;
        if (record_size > directory_end - cursor) {
            qw_zip_report(error, QW_STATUS_ERR_FORMAT, "office/zip_directory",
                          "a central directory record is truncated");
            return NULL;
        }
        if (name_length > QW_ZIP_MAX_NAME) {
            qw_zip_report(error, QW_STATUS_ERR_FORMAT, "office/zip_directory",
                          "a ZIP entry name is longer than the limit");
            return NULL;
        }
        name = header + QW_ZIP_CENTRAL_SIZE;
        if (memchr(name, 0, (size_t)name_length) != NULL) {
            qw_zip_report(error, QW_STATUS_ERR_FORMAT, "office/zip_directory",
                          "a ZIP entry name contains a NUL byte");
            return NULL;
        }
        compressed_size = qw_zip_read_u32(header + 20u);
        uncompressed_size = qw_zip_read_u32(header + 24u);
        local_offset = qw_zip_read_u32(header + 42u);
        if (compressed_size == QW_ZIP_SENTINEL32 ||
            uncompressed_size == QW_ZIP_SENTINEL32 ||
            local_offset == QW_ZIP_SENTINEL32) {
            qw_zip_report(error, QW_STATUS_ERR_UNSUPPORTED, "office/zip64",
                          "ZIP64 entries are not supported");
            return NULL;
        }
        if (qw_zip_read_u16(header + 34u) != 0u) {
            qw_zip_report(error, QW_STATUS_ERR_FORMAT, "office/zip_multidisk",
                          "multi-disk ZIP entries are not supported");
            return NULL;
        }
        if ((size_t)local_offset > size ||
            size - (size_t)local_offset < QW_ZIP_LOCAL_SIZE) {
            qw_zip_report(error, QW_STATUS_ERR_FORMAT, "office/zip_directory",
                          "a ZIP local file header lies outside the archive");
            return NULL;
        }
        if ((uint64_t)uncompressed_size > budget - uncompressed_total) {
            qw_zip_report(error, QW_STATUS_ERR_RESOURCE_LIMIT,
                          "office/zip_budget",
                          "the archive expands beyond the uncompressed budget");
            return NULL;
        }
        uncompressed_total += (uint64_t)uncompressed_size;

        zip->entries[i].name = qw_arena_strndup(arena, (const char *)name,
                                                (size_t)name_length);
        if (zip->entries[i].name == NULL) {
            qw_zip_report(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                          "office/zip_out_of_memory",
                          "cannot allocate a ZIP entry name");
            return NULL;
        }
        zip->entries[i].name_length = (size_t)name_length;
        zip->entries[i].size = (size_t)uncompressed_size;
        zip->entries[i].compressed_size = (size_t)compressed_size;
        zip->entries[i].method = (int)qw_zip_read_u16(header + 10u);
        zip->entries[i].flags = (unsigned)qw_zip_read_u16(header + 8u);
        zip->entries[i].local_offset = (size_t)local_offset;
        zip->crcs[i] = qw_zip_read_u32(header + 16u);
        cursor += record_size;
    }
    if (cursor != directory_end) {
        qw_zip_report(error, QW_STATUS_ERR_FORMAT, "office/zip_directory",
                      "the central directory size does not match its entries");
        return NULL;
    }
    zip->count = entry_count;
    return zip;
}

void qw_zip_close(QwZip *zip) {
    if (zip == NULL) {
        return;
    }
    /* Every allocation belongs to the arena: just make later calls harmless. */
    memset(zip, 0, sizeof(*zip));
}

size_t qw_zip_entry_count(const QwZip *zip) {
    return zip == NULL ? 0u : zip->count;
}

const QwZipEntry *qw_zip_entry_at(const QwZip *zip,
                                               size_t index) {
    if (zip == NULL || zip->entries == NULL || index >= zip->count) {
        return NULL;
    }
    return &zip->entries[index];
}

const QwZipEntry *qw_zip_find(const QwZip *zip,
                                           const char *name) {
    size_t name_length;
    size_t i;

    if (zip == NULL || name == NULL || zip->entries == NULL) {
        return NULL;
    }
    name_length = strlen(name);
    for (i = 0; i < zip->count; i++) {
        if (zip->entries[i].name_length == name_length &&
            memcmp(zip->entries[i].name, name, name_length) == 0) {
            return &zip->entries[i];
        }
    }
    return NULL;
}

QwStatus qw_zip_read(QwZip *zip, const QwZipEntry *entry,
                       QwBuffer *out, QwError *error) {
    size_t entry_index = 0;
    size_t initial_size;
    size_t header_size;
    size_t data_offset;
    const uint8_t *local;
    const uint8_t *payload;
    uint16_t local_flags;
    uint16_t local_name_length;
    uint16_t local_extra_length;
    uint32_t crc;
    int status;

    if (error != NULL) {
        qw_error_clear(error);
    }
    if (zip == NULL || entry == NULL || out == NULL) {
        return qw_zip_report(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                             "office/zip_argument",
                             "a ZIP handle, an entry and an output buffer are "
                             "required");
    }
    if (!qw_zip_entry_index(zip, entry, &entry_index)) {
        return qw_zip_report(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                             "office/zip_argument",
                             "the entry does not belong to this archive");
    }
    initial_size = out->size;
    if ((entry->flags & (unsigned)QW_ZIP_FLAG_ENCRYPTED) != 0u) {
        return qw_zip_report(error, QW_STATUS_ERR_SECURITY,
                             "office/zip_encrypted",
                             "encrypted ZIP entries are not supported");
    }
    if (entry->method != (int)QW_ZIP_METHOD_STORED &&
        entry->method != (int)QW_ZIP_METHOD_DEFLATE) {
        return qw_zip_report(error, QW_STATUS_ERR_UNSUPPORTED,
                             "office/zip_method",
                             "the ZIP entry uses an unsupported compression "
                             "method");
    }
    if (entry->local_offset > zip->size ||
        zip->size - entry->local_offset < QW_ZIP_LOCAL_SIZE) {
        return qw_zip_report(error, QW_STATUS_ERR_FORMAT,
                             "office/zip_truncated",
                             "the ZIP local file header is truncated");
    }
    local = zip->data + entry->local_offset;
    if (qw_zip_read_u32(local) != QW_ZIP_LOCAL_SIGNATURE) {
        return qw_zip_report(error, QW_STATUS_ERR_FORMAT,
                             "office/zip_corrupt",
                             "the ZIP local file header signature is invalid");
    }
    local_flags = qw_zip_read_u16(local + 6u);
    if ((local_flags & QW_ZIP_FLAG_ENCRYPTED) != 0u) {
        return qw_zip_report(error, QW_STATUS_ERR_SECURITY,
                             "office/zip_encrypted",
                             "encrypted ZIP entries are not supported");
    }
    local_name_length = qw_zip_read_u16(local + 26u);
    local_extra_length = qw_zip_read_u16(local + 28u);
    header_size = QW_ZIP_LOCAL_SIZE + (size_t)local_name_length +
                  (size_t)local_extra_length;
    if (header_size > zip->size - entry->local_offset) {
        return qw_zip_report(error, QW_STATUS_ERR_FORMAT,
                             "office/zip_truncated",
                             "the ZIP local file header is truncated");
    }
    data_offset = entry->local_offset + header_size;
    if (entry->compressed_size > zip->size - data_offset) {
        return qw_zip_report(error, QW_STATUS_ERR_FORMAT,
                             "office/zip_truncated",
                             "the ZIP entry data is truncated");
    }
    payload = zip->data + data_offset;

    if (entry->method == (int)QW_ZIP_METHOD_STORED) {
        if (entry->size != entry->compressed_size) {
            return qw_zip_report(error, QW_STATUS_ERR_FORMAT,
                                 "office/zip_corrupt",
                                 "a stored ZIP entry declares inconsistent "
                                 "sizes");
        }
        if (entry->compressed_size > 0u) {
            status = qw_buffer_append(out, payload, entry->compressed_size);
            if (status != QW_STATUS_OK) {
                out->size = initial_size;
                return qw_zip_report(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                     "office/zip_out_of_memory",
                                     "cannot grow the output buffer for a "
                                     "stored ZIP entry");
            }
        }
    } else {
        QwError inflate_error;
        size_t max_output;

        qw_error_clear(&inflate_error);
        if (entry->compressed_size == 0u) {
            return qw_zip_report(error, QW_STATUS_ERR_FORMAT,
                                 "office/zip_truncated",
                                 "the deflated ZIP entry has no payload");
        }
        if (entry->size > (size_t)-1 - QW_ZIP_INFLATE_SLACK) {
            return qw_zip_report(error, QW_STATUS_ERR_FORMAT,
                                 "office/zip_corrupt",
                                 "the ZIP entry declares an impossible size");
        }
        if (entry->compressed_size > 0u && zip->max_inflate_ratio > 0u &&
            zip->max_inflate_ratio <=
                UINT64_MAX / (uint64_t)entry->compressed_size &&
            (uint64_t)entry->size >
                (uint64_t)entry->compressed_size * zip->max_inflate_ratio) {
            return qw_zip_report(error, QW_STATUS_ERR_RESOURCE_LIMIT,
                                 "office/zip_inflate_ratio",
                                 "the ZIP entry exceeds the configured inflate "
                                 "ratio");
        }
        max_output = entry->size + QW_ZIP_INFLATE_SLACK;
        if (zip->budget != 0u && zip->budget < (uint64_t)max_output &&
            zip->budget >= (uint64_t)entry->size) {
            max_output = (size_t)zip->budget;
        }
        status = qw_inflate(payload, entry->compressed_size, max_output, out,
                            &inflate_error);
        if (status != QW_STATUS_OK) {
            out->size = initial_size;
            if (inflate_error.status == QW_STATUS_ERR_RESOURCE_LIMIT) {
                return qw_zip_report(error, QW_STATUS_ERR_RESOURCE_LIMIT,
                                     "office/zip_budget",
                                     "the inflated ZIP entry exceeds its "
                                     "budget");
            }
            if (inflate_error.status == QW_STATUS_ERR_OUT_OF_MEMORY) {
                return qw_zip_report(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                                     "office/zip_out_of_memory",
                                     "cannot grow the output buffer for a "
                                     "deflated ZIP entry");
            }
            if (inflate_error.status == QW_STATUS_ERR_UNSUPPORTED) {
                return qw_zip_report(error, QW_STATUS_ERR_UNSUPPORTED,
                                     "office/zip_method",
                                     "the DEFLATE stream needs an unsupported "
                                     "feature");
            }
            if (strcmp(inflate_error.code, "flate/truncated") == 0) {
                return qw_zip_report(error, QW_STATUS_ERR_FORMAT,
                                     "office/zip_truncated",
                                     "the deflated ZIP entry ends early");
            }
            return qw_zip_report(error, QW_STATUS_ERR_FORMAT,
                                 "office/zip_corrupt",
                                 "the deflated ZIP entry is corrupt");
        }
        if (out->size - initial_size != entry->size) {
            out->size = initial_size;
            return qw_zip_report(error, QW_STATUS_ERR_FORMAT,
                                 "office/zip_corrupt",
                                 "the inflated size does not match the central "
                                 "directory");
        }
    }

    crc = entry->size == 0u
              ? 0u
              : qw_zip_crc32(out->data + initial_size, entry->size);
    if (crc != zip->crcs[entry_index]) {
        out->size = initial_size;
        return qw_zip_report(error, QW_STATUS_ERR_FORMAT, "office/zip_crc",
                             "the ZIP entry CRC-32 does not match its content");
    }
    return QW_STATUS_OK;
}
