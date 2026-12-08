#ifndef QUIREWISE_CORE_FLATE_H
#define QUIREWISE_CORE_FLATE_H

/*
 * Zero-dependency DEFLATE decoder (RFC 1951) with the zlib wrapper (RFC 1950).
 *
 * PDF FlateDecode streams are usually zlib wrapped but some producers emit bare
 * DEFLATE data; qw_inflate accepts either form. Output is appended to the
 * caller's QwBuffer in chunks, so a stream that declares (or implies) a large
 * result cannot force a single huge allocation up front.
 */

#include "quirewise/core/base.h"
#include "quirewise/types/status.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Inflates a zlib-wrapped or raw DEFLATE stream. max_output == 0 means 64 MiB.
 * Appends to `out`. Returns QW_STATUS_OK on success.
 *
 * Errors: FORMAT code "flate/truncated" (input ends early), "flate/corrupt"
 * (invalid block/Huffman data), "flate/checksum" (zlib Adler-32 mismatch),
 * RESOURCE code "flate/budget" (declared output exceeds max_output),
 * INVALID_ARGUMENT for null/zero-size input. A stream that requests a preset
 * dictionary is rejected with UNSUPPORTED code "flate/dictionary".
 *
 * On failure the bytes produced before the error may already be appended to
 * `out`; the caller still owns and must free the buffer.
 */
QW_API QwStatus qw_inflate(const void *data, size_t size, size_t max_output,
                      QwBuffer *out, QwError *error);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_CORE_FLATE_H */
