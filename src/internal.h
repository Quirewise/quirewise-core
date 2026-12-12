#ifndef QUIREWISE_CORE_INTERNAL_H
#define QUIREWISE_CORE_INTERNAL_H

/* Private declarations for Quirewise::Core. Not installed. */

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/base.h"
#include "quirewise/core/io.h"
#include "quirewise/core/ir.h"
#include "quirewise/core/provider.h"
#include "quirewise/core/registry.h"
#include "quirewise/core/repair.h"
#include "quirewise/core/report.h"
#include "quirewise/types/status.h"

/* ------------------------------------------------------------- arena ----- */

typedef struct QwArenaBlock {
    struct QwArenaBlock *next;
    size_t used;
    size_t capacity;
    unsigned char data[1];
} QwArenaBlock;

struct QwArena {
    QwArenaBlock *head;
    size_t block_size;
    size_t bytes;
    size_t big_count;
    size_t big_bytes;
    size_t huge_count;
    size_t huge_bytes;
};

/* --------------------------------------------------------- growable vec -- */

int qw_grow_array(QwArena *arena, void **items, size_t *capacity,
                  size_t item_size, size_t needed);

/* ------------------------------------------------------------- vectors --- */
/* Typed vector layouts; growth happens through qw_grow_array. */

#define QW_VEC_DECL(Name, Type)   \
    typedef struct Name {         \
        Type *items;              \
        size_t count;             \
        size_t capacity;          \
    } Name

QW_VEC_DECL(QwRunVec, QwRun);
QW_VEC_DECL(QwCellRangeVec, QwCellRange);
QW_VEC_DECL(QwLinkVec, QwLink);
QW_VEC_DECL(QwWarningVec, QwWarning);
QW_VEC_DECL(QwLossVec, QwLoss);
QW_VEC_DECL(QwByteRangeVec, QwByteRange);
QW_VEC_DECL(QwRepairActionVec, QwRepairAction);
QW_VEC_DECL(QwSheetCellVec, QwSheetCell);
QW_VEC_DECL(QwFixedTextRunVec, QwFixedTextRun);

/* --------------------------------------------------------------- boxes --- */
/* A box owns the public view struct plus the growth state of its children. */

struct QwDocumentBuilder;

typedef struct QwBlockBox {
    QwBlock block;
    QwRunVec runs;
    struct QwDocumentBuilder *owner;
} QwBlockBox;

typedef struct QwBlockBoxVec {
    QwBlockBox *items;
    size_t count;
    size_t capacity;
} QwBlockBoxVec;

typedef struct QwSectionBox {
    QwSection section;
    QwBlockBoxVec blocks;
    struct QwDocumentBuilder *owner;
} QwSectionBox;

typedef struct QwSectionBoxVec {
    QwSectionBox *items;
    size_t count;
    size_t capacity;
} QwSectionBoxVec;

typedef struct QwFixedBlockBox {
    QwFixedBlock block;
    QwFixedTextRunVec runs;
    struct QwDocumentBuilder *owner;
} QwFixedBlockBox;

typedef struct QwFixedBlockBoxVec {
    QwFixedBlockBox *items;
    size_t count;
    size_t capacity;
} QwFixedBlockBoxVec;

typedef struct QwFixedPageBox {
    QwFixedPage page;
    QwFixedBlockBoxVec blocks;
    struct QwDocumentBuilder *owner;
    size_t block_counter;
} QwFixedPageBox;

typedef struct QwFixedPageBoxVec {
    QwFixedPageBox *items;
    size_t count;
    size_t capacity;
} QwFixedPageBoxVec;

typedef struct QwShapeBox {
    QwShape shape;
    QwRunVec runs;
    struct QwDocumentBuilder *owner;
} QwShapeBox;

typedef struct QwShapeBoxVec {
    QwShapeBox *items;
    size_t count;
    size_t capacity;
} QwShapeBoxVec;

typedef struct QwSlideBox {
    QwSlide slide;
    QwShapeBoxVec shapes;
    struct QwDocumentBuilder *owner;
    size_t shape_counter;
} QwSlideBox;

typedef struct QwSlideBoxVec {
    QwSlideBox *items;
    size_t count;
    size_t capacity;
} QwSlideBoxVec;

typedef struct QwWorksheetBox {
    QwWorksheet sheet;
    QwSheetCellVec cells;
    QwCellRangeVec merges;
    struct QwDocumentBuilder *owner;
} QwWorksheetBox;

typedef struct QwWorksheetBoxVec {
    QwWorksheetBox *items;
    size_t count;
    size_t capacity;
} QwWorksheetBoxVec;

/* ------------------------------------------------------------ document --- */

struct QwDocument {
    QwArena *arena;
    QwSourceInfo source;
    uint8_t *raw_source;
    size_t raw_source_size;
    QwMetadata metadata;
    QwProvenance provenance;
    QwLink *links;
    size_t link_count;
    QwWarning *warnings;
    size_t warning_count;
    QwLoss *losses;
    size_t loss_count;
    QwFlowView flow;
    QwFixedView fixed;
    QwPresentationView presentation;
    QwSheetView sheet;
    uint32_t view_mask;
    QwMetrics metrics;
    char *id;
};

/* ------------------------------------------------------------- builder --- */

struct QwDocumentBuilder {
    QwDocument doc;
    int finalized;

    char *source_sha256;
    char *options_hash;
    char *explicit_id;

    char *reader_id;
    char *reader_version;
    char *provenance_options_hash;
    double provenance_confidence;
    int has_provenance_confidence;
    int provenance_set;

    size_t flow_block_counter;

    QwSectionBoxVec sections;
    QwFixedPageBoxVec pages;
    QwSlideBoxVec slides;
    QwWorksheetBoxVec worksheets;
    QwLinkVec links;
    QwWarningVec warnings;
    QwLossVec losses;
    QwByteRangeVec ranges;
};

/* -------------------------------------------------------------- report --- */

struct QwReport {
    QwArena *arena;
    QwError error;
    QwWarningVec warnings;
    QwLossVec losses;
    QwRepairActionVec actions;
    QwMetrics metrics;
};

/* -------------------------------------------------------------- sha256 --- */

typedef struct QwSha256Ctx {
    uint32_t state[8];
    uint64_t bit_count;
    unsigned char buffer[64];
    size_t buffer_size;
} QwSha256Ctx;

void qw_sha256_init(QwSha256Ctx *ctx);
void qw_sha256_update(QwSha256Ctx *ctx, const void *data, size_t size);
void qw_sha256_final(QwSha256Ctx *ctx, unsigned char digest[32]);
void qw_sha256_hex(const void *data, size_t size, char out[65]);
/* Arena allocated "sha256:<hex>" tag. */
char *qw_sha256_tag(QwArena *arena, const void *data, size_t size);
void qw_sha256_hex_from_ctx(const QwSha256Ctx *ctx, char out[65]);

/* -------------------------------------------------------------- base64 --- */

int qw_base64_encode_append(QwBuffer *out, const void *data, size_t size);
/* Decodes into arena memory; sets *out_size. */
int qw_base64_decode(QwArena *arena, const char *text, size_t length,
                     uint8_t **out, size_t *out_size);

/* ---------------------------------------------------------------- json --- */

void qw_json_escape(QwBuffer *out, const char *text);
void qw_json_number(QwBuffer *out, double value);
void qw_json_uint(QwBuffer *out, uint64_t value);
void qw_json_bool(QwBuffer *out, int value);
void qw_json_indent(QwBuffer *out, int depth);

/* --------------------------------------------------------------- util ---- */

char *qw_format_double(QwArena *arena, double value);
int qw_string_equal(const char *a, const char *b);
int qw_string_equal_nocase(const char *a, const char *b);
const char *qw_skip_ws(const char *p, const char *end);
char *qw_trim_utf8_bom_dup(QwArena *arena, const char *data, size_t size,
                           size_t *out_size);

/* -------------------------------------------------- guarded source ------- */

/*
 * Wraps a source with cancellation checks, byte counters and an optional
 * incremental SHA-256 of the bytes the provider consumes. Used by qw_read.
 */
typedef struct QwGuardedSource QwGuardedSource;

QwGuardedSource *qw_guard_source_create(QwSource *inner, QwCancelFn cancel,
                                        void *context, QwMetrics *metrics,
                                        int enable_hash);
void qw_guard_source_view(QwGuardedSource *guard, QwSource *out);
int qw_guard_source_cancelled(const QwGuardedSource *guard);
void qw_guard_source_hash_hex(const QwGuardedSource *guard, char out[65]);
void qw_guard_source_destroy(QwGuardedSource *guard);

/* Full-pass SHA-256 of a seekable source; leaves the source at offset 0. */
int qw_source_sha256(QwSource *source, char out[65], QwError *error);

/* Internal document assembly used by api.c and json_read.c. */
int qw_builder_add_warning_internal(QwDocumentBuilder *builder,
                                    const char *code, const char *message,
                                    const char *location);
int qw_builder_add_loss_internal(QwDocumentBuilder *builder,
                                 QwLossFeature feature,
                                 QwLossSeverity severity, const char *detail);
void qw_builder_adopt_report(QwDocumentBuilder *builder,
                             const QwReport *report);

/* Returns the canonical view kind of a document: the view a writer should
 * prefer when the target declares no preference. */
QwViewKind qw_document_native_view(const QwDocument *document);

#endif /* QUIREWISE_CORE_INTERNAL_H */
