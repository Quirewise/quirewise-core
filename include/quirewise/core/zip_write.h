#ifndef QUIREWISE_CORE_ZIP_WRITE_H
#define QUIREWISE_CORE_ZIP_WRITE_H

/*
 * Minimal deterministic ZIP writer for format providers.
 *
 * Entries are stored (method 0) and written in insertion order with a fixed
 * 1980-01-01 timestamp, no extra fields and no data descriptors, so the same
 * part list always produces byte-identical archives. CRC-32 is computed while
 * copying the bytes; central directory offsets are 32-bit only.
 */

#include <stddef.h>
#include <stdint.h>

#include "quirewise/core/base.h"
#include "quirewise/core/io.h"
#include "quirewise/types/status.h"

typedef struct QwZipWriter QwZipWriter;

QwZipWriter *qw_zip_writer_create(QwArena *arena);
QwStatus qw_zip_writer_add(QwZipWriter *writer, const char *name,
                             const void *data, size_t size);
QwStatus qw_zip_writer_finish(QwZipWriter *writer, QwBuffer *out);

#endif /* QUIREWISE_CORE_ZIP_WRITE_H */
