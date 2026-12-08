#ifndef QUIREWISE_CORE_SERIALIZE_H
#define QUIREWISE_CORE_SERIALIZE_H

/*
 * IR v1 serialization (V0.4_PLAN.md §5.6).
 *
 * The JSON form is canonical: fixed key order, fixed float formatting (up to six
 * decimals, trailing zeros removed), arrays in document order, no generation
 * time, no UUID and no random value. Serializing the same document twice yields
 * identical bytes; parsing and re-serializing yields the same bytes again.
 *
 * Unknown fields are ignored on parse. Adding fields is compatible; changing a
 * field's meaning requires a schema major bump.
 */

#include "quirewise/core/base.h"
#include "quirewise/core/ir.h"
#include "quirewise/types/status.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Format ids accepted by qw_document_serialize. */
#define QW_IR_FORMAT_JSON "json"                /* canonical, two-space indent */

/*
 * Serializes a document. `out` receives the bytes; it is appended to, so the
 * caller initializes and frees it. Returns 0 on success.
 */
QW_API QwStatus qw_document_serialize(const QwDocument *document, const char *format,
                                 QwBuffer *out);

/* Parses an IR v1 JSON document into an owned document. */
QW_API QwStatus qw_document_parse(const void *json, size_t size,
                             QwDocument **out_document, QwError *error);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_CORE_SERIALIZE_H */
