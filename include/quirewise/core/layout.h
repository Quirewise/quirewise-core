#ifndef QUIREWISE_CORE_LAYOUT_H
#define QUIREWISE_CORE_LAYOUT_H

/*
 * Geometry layout and reading order (V0.4_PLAN.md §10).
 *
 * The layout engine turns a Fixed view (pages, coordinates, text runs) into a
 * Flow view (paragraph blocks in reading order). It is deliberately heuristic
 * and deterministic: the same input always produces the same order. Confidence
 * is recorded on every produced block and reported in the stats.
 *
 * Current scope (G2): line clustering by baseline, paragraph grouping by
 * vertical gap inside a column, gutter based column detection (1..max_columns)
 * and column-major reading order. Table reconstruction and heading detection
 * are later G2/G3 refinements; when a table cannot be structured the Fixed view
 * is kept and a warning is reported instead of fabricating structure.
 */

#include "quirewise/core/ir.h"
#include "quirewise/core/report.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct QwLayoutOptions {
    size_t struct_size;
    /* Vertical tolerance for putting two runs on the same line, as a fraction
     * of the larger font size. Default 0.40. */
    double line_tolerance;
    /* A gap larger than this fraction of the line height starts a new block.
     * Default 0.80. */
    double paragraph_gap_factor;
    /* Minimum empty horizontal band that separates two columns, in points.
     * Default 12.0. */
    double column_gutter;
    /* Upper bound for detected columns. Default 8. */
    size_t max_columns;
    /* 0 disables column detection (everything is one column). Default 1. */
    int detect_columns;
} QwLayoutOptions;

QW_API void qw_layout_options_init(QwLayoutOptions *options);

typedef struct QwLayoutStats {
    size_t pages;
    size_t lines;
    size_t blocks;
    size_t columns;      /* maximum columns detected on a page */
    double confidence;   /* 0..1, valid when has_confidence */
    int has_confidence;
} QwLayoutStats;

/*
 * Appends one Flow section to `builder` for the Fixed view of `document`.
 *
 * Behaviour:
 *  - every page contributes its lines in reading order; pages are separated by
 *    a QW_BLOCK_PAGE_BREAK block (not after the last page);
 *  - adjacent lines in the same column become one paragraph when their gap is
 *    below the paragraph threshold;
 *  - each produced block carries a bbox and a confidence, and a
 *    QW_LINK_FLOW_TO_FIXED link back to its page/bbox is recorded;
 *  - runs keep font name, size and color from the fixed text runs.
 *
 * Returns QW_STATUS_ERR_UNSUPPORTED when the document has no Fixed view and
 * QW_STATUS_ERR_INVALID_ARGUMENT for null arguments. `stats` and `report` may be
 * NULL. Nothing is appended when the Fixed view has no text runs; an empty
 * section is still created so the Flow view is present.
 */
QW_API QwStatus qw_layout_fixed_to_flow(const QwDocument *document,
                                   QwDocumentBuilder *builder,
                                   const QwLayoutOptions *options,
                                   QwLayoutStats *stats, QwReport *report);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_CORE_LAYOUT_H */
