#ifndef QUIREWISE_CORE_PROVIDER_H
#define QUIREWISE_CORE_PROVIDER_H

/*
 * Provider contract (V0.4_PLAN.md §4.5, §8).
 *
 * A provider is a static descriptor plus two functions: read (source -> views)
 * and optionally write (document -> target). It owns no global mutable state,
 * reads through a QwSource, writes through a QwSink, and reports through the
 * shared error taxonomy and report.
 *
 * The descriptor is the single source of truth for the capability matrix: tier,
 * quality, views, repair levels, accepted views, preserved features and
 * conformance metadata. Hand written support tables are forbidden.
 */

#include "quirewise/core/base.h"
#include "quirewise/core/ir.h"
#include "quirewise/core/repair.h"

#ifdef __cplusplus
extern "C" {
#endif

struct QwReadOptions;
struct QwWriteOptions;

/*
 * Magic rule for format recognition. A rule matches when the source begins
 * with `bytes` at `offset` (offset counts from the start of the source).
 * `confidence` is 1..100; detection picks the highest confidence match.
 */
typedef struct QwMagic {
    const uint8_t *bytes;
    size_t length;
    size_t offset;
    const char *format;   /* canonical format id this rule proves */
    int confidence;
} QwMagic;

/* Extension to format mapping; the extension is only a hint. */
typedef struct QwExtension {
    const char *extension;  /* ".pdf" */
    const char *format;     /* "pdf" */
} QwExtension;

typedef struct QwProvider QwProvider;

/* Reads a source into a document builder. Reports through `report`. */
typedef int (*QwProviderReadFn)(const QwProvider *provider, QwSource *source,
                                const struct QwReadOptions *options,
                                QwDocumentBuilder *builder, QwReport *report);

/* Writes a document to a sink. Reports through `report`. */
typedef int (*QwProviderWriteFn)(const QwProvider *provider,
                                 const QwDocument *document,
                                 const struct QwWriteOptions *options,
                                 QwSink *sink, QwReport *report);

typedef struct QwProviderReadDesc {
    uint32_t views;            /* QW_VIEW_MASK of views this reader can produce */
    QwTier tier;
    QwQuality quality;
    uint32_t repair_levels;    /* QW_REPAIR_MASK_* of supported levels */
    QwProviderReadFn run;
} QwProviderReadDesc;

typedef struct QwProviderWriteDesc {
    const char *const *targets;  /* canonical target format ids */
    size_t target_count;
    uint32_t accepts;            /* QW_VIEW_MASK of views this writer accepts */
    /* Views that are native to the target format; preferred during conversion. */
    uint32_t native_views;
    uint32_t preserves;          /* QwLossFeature mask the writer preserves */
    QwTier tier;
    QwQuality quality;
    QwProviderWriteFn run;
} QwProviderWriteDesc;

typedef struct QwProviderConformance {
    const char *corpus;          /* logical reference corpus/<owner-repo>/<name>@<version>, resolved by the CLI corpus lock; may be NULL */
    const char *const *oracle;   /* external oracle names, may be NULL */
    size_t oracle_count;
    const char *report;          /* reports/<owner-repo>/<name>.json produced by the CLI runner; may be NULL */
} QwProviderConformance;

/*
 * Optional path-based read capability (v0.5, ADR-0010).
 *
 * A path reader is registered separately from the byte-oriented provider so the
 * QwProvider ABI stays stable. It is used for multi-file page containers (a PDG
 * book directory, a PDZ file plus its sibling inforule.dat). The descriptor is
 * linked to its provider by `provider_id`; `formats` are the format ids the
 * path reader accepts. `probe` may be NULL when the caller always passes a
 * format hint.
 */
typedef int (*QwProviderPathReadFn)(const QwProvider *provider,
                                    const char *utf8_path,
                                    const struct QwReadOptions *options,
                                    QwDocumentBuilder *builder,
                                    QwReport *report);

typedef struct QwPathReadDesc {
    const char *provider_id;     /* id of the owning provider */
    const char *const *formats;  /* format ids handled by the path reader */
    size_t format_count;
    uint32_t views;              /* QW_VIEW_MASK of produced views */
    QwTier tier;
    QwQuality quality;
    uint32_t repair_levels;      /* QW_REPAIR_MASK_* */
    int (*probe)(const char *utf8_path);
    QwProviderPathReadFn run;
} QwPathReadDesc;

struct QwProvider {
    const char *id;              /* stable provider id, e.g. "txt" */
    const char *version;         /* provider contract version, e.g. "1" */
    const char *const *formats;  /* formats this provider reads */
    size_t format_count;
    const QwExtension *extensions;
    size_t extension_count;
    QwProviderReadDesc read;     /* read.run may be NULL for write-only providers */
    QwProviderWriteDesc write;   /* write.run may be NULL for read-only providers */
    QwLimits limits;             /* provider specific ceilings; zero means core default */
    QwProviderConformance conformance;
    const QwMagic *magic;
    size_t magic_count;
};

/* Human readable tier and quality tokens used by generated documentation. */
QW_API const char *qw_tier_name(QwTier tier);
QW_API const char *qw_quality_name(QwQuality quality);
QW_API const char *qw_view_name(QwViewKind kind);
QW_API const char *qw_feature_name(QwLossFeature feature);
QW_API const char *qw_loss_severity_name(QwLossSeverity severity);
QW_API const char *qw_block_kind_name(QwBlockKind kind);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_CORE_PROVIDER_H */
