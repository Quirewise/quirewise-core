#ifndef QUIREWISE_CORE_API_H
#define QUIREWISE_CORE_API_H

/*
 * Public verbs (V0.4_PLAN.md §5.8, §6).
 *
 * Exactly three verbs exist: read, write, convert. Validation, repair and
 * extraction are not public verbs; repair is a read option, validation is an
 * internal conformance gate.
 *
 * All option structs start with struct_size so fields can be appended without
 * breaking the ABI. Use the matching qw_*_options_init function before filling
 * fields.
 */

#include "quirewise/core/base.h"
#include "quirewise/core/io.h"
#include "quirewise/core/ir.h"
#include "quirewise/core/repair.h"
#include "quirewise/types/status.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct QwReadOptions {
    size_t struct_size;
    const char *password;      /* encrypted input; NULL when not encrypted */
    const char *source_path;   /* optional hint for provenance; not used to detect */
    const char *format_hint;   /* optional format id used when magic cannot decide */
    size_t page_first;         /* 0-based, inclusive; used when has_page_range */
    size_t page_last;          /* 0-based, inclusive */
    int has_page_range;
    int repair_level;          /* QwRepairLevel */
    QwLimits limits;
    uint32_t view_hints;       /* QW_VIEW_MASK of desired views; 0 = provider
                                * default (all supported views; the PDF
                                * provider defaults to Fixed-only) */
    QwCancelFn cancel;
    void *cancel_context;
    /* The caller only needs metadata; readers may skip content extraction. */
    int metadata_only;
    int text_only; /* text output: skip glyph images */
    /* Skip glyph image runs in any output mode (structured IR stays
     * text-only for readers whose fonts lack extractable glyphs). */
    int skip_glyph_images;
} QwReadOptions;

typedef struct QwWriteOptions {
    size_t struct_size;
    int view;                  /* -1 = automatic, else QwViewKind */
    int overwrite;
    const char *profile;       /* optional, e.g. "pdf/a-2b"; not a T1 gate */
    QwLimits limits;
    QwCancelFn cancel;
    void *cancel_context;
} QwWriteOptions;

typedef struct QwConvertOptions {
    size_t struct_size;
    const char *password;
    const char *source_path;
    const char *format_hint;
    size_t page_first;
    size_t page_last;
    int has_page_range;
    int repair_level;
    int view;                  /* -1 = automatic */
    int overwrite;
    const char *profile;
    QwLimits limits;
    QwCancelFn cancel;
    void *cancel_context;
} QwConvertOptions;

QW_API void qw_read_options_init(QwReadOptions *options);
QW_API void qw_write_options_init(QwWriteOptions *options);
QW_API void qw_convert_options_init(QwConvertOptions *options);

/*
 * Reads a source into an owned document. On failure *out_document is NULL.
 * `report` may be NULL. The source remains owned by the caller.
 */
QW_API QwStatus qw_read(QwSource *source, const QwReadOptions *options,
                   QwDocument **out_document, QwReport *report);

/*
 * Writes a document to a sink. `target` is the canonical target format id
 * (for example "txt"). The sink is flushed but not closed.
 */
QW_API QwStatus qw_write(const QwDocument *document, const char *target,
                    const QwWriteOptions *options, QwSink *sink,
                    QwReport *report);

/*
 * Reads a source and writes the result to `target` through a sink, selecting a
 * view the writer accepts and recording every loss.
 */
QW_API QwStatus qw_convert(QwSource *source, const char *target,
                      const QwConvertOptions *options, QwSink *sink,
                      QwReport *report);

/*
 * Path verbs (v0.5, ADR-0010).
 *
 * `qw_read_path` accepts a regular file (delegating to qw_read) or a directory.
 * A directory is handled by the path reader registered for the format hint
 * (for example "pdg"); when the hint is empty the registered path readers are
 * probed in registry order. The document id is derived from the sorted
 * immediate file names plus each file's SHA-256, so it is deterministic.
 *
 * `qw_convert_path` is qw_read_path + qw_write with the same view selection.
 */
QW_API QwStatus qw_read_path(const char *utf8_path, const QwReadOptions *options,
                        QwDocument **out_document, QwReport *report);
QW_API QwStatus qw_convert_path(const char *utf8_path, const char *target,
                           const QwConvertOptions *options, QwSink *sink,
                           QwReport *report);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_CORE_API_H */
