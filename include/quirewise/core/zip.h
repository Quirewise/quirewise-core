#ifndef QUIREWISE_CORE_ZIP_H
#define QUIREWISE_CORE_ZIP_H

/*
 * ZIP container reader (single-disk, non-ZIP64, stored or deflated entries).
 * A generic container utility used by the Office and ebook providers; it knows
 * nothing about documents. Metadata is arena owned; the archive handle and the
 * entries point into the caller's buffer, which must outlive them.
 */

#include "quirewise/core/base.h"
#include "quirewise/core/io.h"
#include "quirewise/types/status.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct QwZip QwZip;

typedef struct QwZipEntry {
    const char *name; /* UTF-8, arena owned */
    size_t name_length;
    size_t size;            /* uncompressed */
    size_t compressed_size; /* raw bytes in the archive */
    int method;             /* 0 stored, 8 deflate */
    unsigned flags;
    size_t local_offset;
} QwZipEntry;

/* Opens a ZIP archive from an in-memory buffer (the whole package). */
QwZip *qw_zip_open(QwArena *arena, const uint8_t *data, size_t size,
                                const QwLimits *limits, QwError *error);
void qw_zip_close(QwZip *zip);

size_t qw_zip_entry_count(const QwZip *zip);
const QwZipEntry *qw_zip_entry_at(const QwZip *zip,
                                               size_t index);
const QwZipEntry *qw_zip_find(const QwZip *zip,
                                           const char *name);

/* Reads and verifies one entry (stored or deflated). */
QwStatus qw_zip_read(QwZip *zip, const QwZipEntry *entry,
                       QwBuffer *out, QwError *error);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_CORE_ZIP_H */
