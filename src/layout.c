#include <stdlib.h>
#include <string.h>

#include "quirewise/core/layout.h"
#include "internal.h"

/* ------------------------------------------------------------- internal --- */

typedef struct QwRunRef {
    const QwFixedTextRun *run;
    QwBBox bbox;
    double center_y;
    double font_size;
    size_t page;
} QwRunRef;

typedef struct QwLine {
    QwBBox bbox;
    double center_y;
    double font_size;
    size_t *refs;      /* indices into the run array */
    size_t count;
    size_t capacity;
    int column;
} QwLine;

typedef struct QwLayoutContext {
    QwRunRef *runs;
    size_t run_count;
    size_t run_capacity;
    QwLine *lines;
    size_t line_count;
    size_t line_capacity;
    QwLayoutOptions options;
    QwReport *report;
    size_t warning_count;
} QwLayoutContext;

static double qw_min(double a, double b) {
    return a < b ? a : b;
}

static double qw_max(double a, double b) {
    return a > b ? a : b;
}

static int qw_bbox_is_valid(const QwBBox *bbox) {
    return bbox->x1 >= bbox->x0 && bbox->y1 >= bbox->y0;
}

static void qw_bbox_union(QwBBox *target, const QwBBox *other) {
    target->x0 = qw_min(target->x0, other->x0);
    target->y0 = qw_min(target->y0, other->y0);
    target->x1 = qw_max(target->x1, other->x1);
    target->y1 = qw_max(target->y1, other->y1);
}

static double qw_line_height(const QwLine *line) {
    double from_bbox = line->bbox.y1 - line->bbox.y0;
    double from_font = line->font_size > 0 ? line->font_size * 1.2 : 0.0;
    return qw_max(from_bbox, from_font);
}

static int qw_push_run(QwLayoutContext *context, const QwRunRef *run) {
    if (context->run_count == context->run_capacity) {
        size_t capacity = context->run_capacity ? context->run_capacity * 2u : 64u;
        QwRunRef *grown =
            (QwRunRef *)realloc(context->runs, capacity * sizeof(QwRunRef));
        if (grown == NULL) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        context->runs = grown;
        context->run_capacity = capacity;
    }
    context->runs[context->run_count++] = *run;
    return QW_STATUS_OK;
}

static int qw_push_line(QwLayoutContext *context, QwLine **out_line) {
    if (context->line_count == context->line_capacity) {
        size_t capacity = context->line_capacity ? context->line_capacity * 2u : 32u;
        QwLine *grown = (QwLine *)realloc(context->lines, capacity * sizeof(QwLine));
        if (grown == NULL) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        context->lines = grown;
        context->line_capacity = capacity;
    }
    memset(&context->lines[context->line_count], 0, sizeof(QwLine));
    *out_line = &context->lines[context->line_count++];
    return QW_STATUS_OK;
}

static int qw_line_add_ref(QwLine *line, size_t index) {
    if (line->count == line->capacity) {
        size_t capacity = line->capacity ? line->capacity * 2u : 8u;
        size_t *grown = (size_t *)realloc(line->refs, capacity * sizeof(size_t));
        if (grown == NULL) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        line->refs = grown;
        line->capacity = capacity;
    }
    line->refs[line->count++] = index;
    return QW_STATUS_OK;
}

/* ------------------------------------------------------------ collecting -- */

static int qw_collect_page_runs(QwLayoutContext *context, const QwFixedPage *page,
                                size_t page_index) {
    size_t block_index;
    for (block_index = 0; block_index < page->block_count; block_index++) {
        const QwFixedBlock *block = &page->blocks[block_index];
        size_t run_index;
        if (block->kind != QW_FIXED_TEXT) {
            continue;
        }
        for (run_index = 0; run_index < block->text_run_count; run_index++) {
            const QwFixedTextRun *run = &block->text_runs[run_index];
            QwRunRef ref;
            if (run->text == NULL || run->text[0] == '\0') {
                continue;
            }
            memset(&ref, 0, sizeof(ref));
            ref.run = run;
            ref.bbox = run->bbox;
            if (!qw_bbox_is_valid(&ref.bbox)) {
                ref.bbox = block->bbox;
            }
            if (!qw_bbox_is_valid(&ref.bbox)) {
                continue;
            }
            ref.center_y = (ref.bbox.y0 + ref.bbox.y1) * 0.5;
            ref.font_size = run->font_size > 0 ? run->font_size : 0.0;
            ref.page = page_index;
            if (qw_push_run(context, &ref) != QW_STATUS_OK) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
        }
    }
    return QW_STATUS_OK;
}

static int qw_compare_runs(const void *left, const void *right) {
    const QwRunRef *a = (const QwRunRef *)left;
    const QwRunRef *b = (const QwRunRef *)right;
    if (a->center_y < b->center_y) {
        return -1;
    }
    if (a->center_y > b->center_y) {
        return 1;
    }
    if (a->bbox.x0 < b->bbox.x0) {
        return -1;
    }
    if (a->bbox.x0 > b->bbox.x0) {
        return 1;
    }
    if (a->page != b->page) {
        return a->page < b->page ? -1 : 1;
    }
    return strcmp(a->run->text != NULL ? a->run->text : "",
                  b->run->text != NULL ? b->run->text : "");
}

/* --------------------------------------------------------------- lines --- */

typedef struct QwBandItem {
    double x0;
    double x1;
    size_t index;
} QwBandItem;

static int qw_compare_band_x(const void *left, const void *right) {
    const QwBandItem *a = (const QwBandItem *)left;
    const QwBandItem *b = (const QwBandItem *)right;
    if (a->x0 < b->x0) {
        return -1;
    }
    if (a->x0 > b->x0) {
        return 1;
    }
    return 0;
}

static void qw_sort_line_refs(QwLayoutContext *context, QwLine *line) {
    size_t i;
    for (i = 1; i < line->count; i++) {
        size_t key = line->refs[i];
        size_t j = i;
        while (j > 0 &&
               context->runs[line->refs[j - 1]].bbox.x0 >
                   context->runs[key].bbox.x0) {
            line->refs[j] = line->refs[j - 1];
            j--;
        }
        line->refs[j] = key;
    }
}

static int qw_build_lines(QwLayoutContext *context) {
    size_t index = 0;
    QwBandItem *band = NULL;
    size_t band_capacity = 0;

    if (context->run_count == 0) {
        return QW_STATUS_OK;
    }
    qsort(context->runs, context->run_count, sizeof(QwRunRef), qw_compare_runs);

    while (index < context->run_count) {
        double tolerance;
        double font_size = context->runs[index].font_size;
        size_t band_begin = index;
        size_t band_count = 0;
        size_t band_index;
        size_t cursor;

        if (font_size < 10.0) {
            font_size = 10.0;
        }
        tolerance = 0.40 * font_size;
        if (tolerance < 1.0) {
            tolerance = 1.0;
        }
        while (index < context->run_count) {
            double delta = context->runs[index].center_y -
                           context->runs[band_begin].center_y;
            if (delta < 0) {
                delta = -delta;
            }
            if (delta > tolerance) {
                break;
            }
            index++;
        }
        band_count = index - band_begin;
        if (band_count > band_capacity) {
            QwBandItem *grown = (QwBandItem *)realloc(
                band, band_count * sizeof(QwBandItem));
            if (grown == NULL) {
                free(band);
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            band = grown;
            band_capacity = band_count;
        }
        for (band_index = 0; band_index < band_count; band_index++) {
            const QwRunRef *run_ref = &context->runs[band_begin + band_index];
            band[band_index].x0 = run_ref->bbox.x0;
            band[band_index].x1 = run_ref->bbox.x1;
            band[band_index].index = band_begin + band_index;
        }
        qsort(band, band_count, sizeof(QwBandItem), qw_compare_band_x);

        cursor = 0;
        while (cursor < band_count) {
            QwLine *line = NULL;
            double previous_right = band[cursor].x1;
            if (qw_push_line(context, &line) != QW_STATUS_OK) {
                free(band);
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            line->bbox = context->runs[band[cursor].index].bbox;
            line->font_size = context->runs[band[cursor].index].font_size;
            if (qw_line_add_ref(line, band[cursor].index) != QW_STATUS_OK) {
                free(band);
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            cursor++;
            while (cursor < band_count) {
                const QwRunRef *run_ref = &context->runs[band[cursor].index];
                double gap = run_ref->bbox.x0 - previous_right;
                double allowed = 2.5 * (line->font_size > 10.0
                                            ? line->font_size
                                            : 10.0);
                if (allowed < context->options.column_gutter) {
                    allowed = context->options.column_gutter;
                }
                if (gap > allowed) {
                    break;
                }
                qw_bbox_union(&line->bbox, &run_ref->bbox);
                if (run_ref->font_size > line->font_size) {
                    line->font_size = run_ref->font_size;
                }
                if (qw_line_add_ref(line, band[cursor].index) != QW_STATUS_OK) {
                    free(band);
                    return QW_STATUS_ERR_OUT_OF_MEMORY;
                }
                previous_right = run_ref->bbox.x1;
                cursor++;
            }
            line->center_y = (line->bbox.y0 + line->bbox.y1) * 0.5;
        }
    }
    free(band);
    return QW_STATUS_OK;
}

/* -------------------------------------------------------------- columns -- */

typedef struct QwInterval {
    double x0;
    double x1;
} QwInterval;

static int qw_compare_intervals(const void *left, const void *right) {
    const QwInterval *a = (const QwInterval *)left;
    const QwInterval *b = (const QwInterval *)right;
    if (a->x0 < b->x0) {
        return -1;
    }
    if (a->x0 > b->x0) {
        return 1;
    }
    return 0;
}

static size_t qw_detect_columns(QwLayoutContext *context, QwLine *lines,
                                size_t line_count, size_t page_index) {
    QwInterval *intervals;
    size_t gap_count = 0;
    double *gaps = NULL;
    size_t i;

    if (context->options.detect_columns == 0 || line_count < 2) {
        return 1;
    }
    intervals = (QwInterval *)malloc(line_count * sizeof(QwInterval));
    if (intervals == NULL) {
        return 1;
    }
    for (i = 0; i < line_count; i++) {
        intervals[i].x0 = lines[i].bbox.x0;
        intervals[i].x1 = lines[i].bbox.x1;
    }
    qsort(intervals, line_count, sizeof(QwInterval), qw_compare_intervals);

    gaps = (double *)malloc((line_count ? line_count : 1u) * sizeof(double));
    if (gaps == NULL) {
        free(intervals);
        return 1;
    }
    {
        double right = intervals[0].x1;
        for (i = 1; i < line_count; i++) {
            if (intervals[i].x0 - right >= context->options.column_gutter) {
                gaps[gap_count++] = (right + intervals[i].x0) * 0.5;
            }
            if (intervals[i].x1 > right) {
                right = intervals[i].x1;
            }
        }
    }
    free(intervals);

    if (gap_count == 0 || gap_count + 1u > context->options.max_columns) {
        free(gaps);
        return 1;
    }
    for (i = 0; i < line_count; i++) {
        size_t column = 0;
        size_t g;
        for (g = 0; g < gap_count; g++) {
            if (lines[i].bbox.x0 >= gaps[g]) {
                column++;
            }
        }
        lines[i].column = (int)column;
    }
    free(gaps);
    (void)page_index;
    return gap_count + 1u;
}

/* -------------------------------------------------------------- order --- */

static int qw_compare_lines_reading(const void *left, const void *right) {
    const QwLine *a = (const QwLine *)left;
    const QwLine *b = (const QwLine *)right;
    if (a->column != b->column) {
        return a->column < b->column ? -1 : 1;
    }
    if (a->bbox.y0 < b->bbox.y0) {
        return -1;
    }
    if (a->bbox.y0 > b->bbox.y0) {
        return 1;
    }
    if (a->bbox.x0 < b->bbox.x0) {
        return -1;
    }
    if (a->bbox.x0 > b->bbox.x0) {
        return 1;
    }
    return 0;
}

/* --------------------------------------------------------------- flow ---- */

static QwBlock *qw_emit_block(QwDocumentBuilder *builder, QwSection *section) {
    QwBlock *block;
    (void)builder;
    block = qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH);
    if (block == NULL) {
        return NULL;
    }
    block->has_confidence = 1;
    block->confidence = 0.80;
    return block;
}

static int qw_append_line_runs(QwDocumentBuilder *builder, QwBlock *block,
                               QwLayoutContext *context, QwLine *line) {
    size_t i;
    qw_sort_line_refs(context, line);
    for (i = 0; i < line->count; i++) {
        const QwRunRef *ref = &context->runs[line->refs[i]];
        QwRun *run = qw_block_add_run(block);
        if (run == NULL) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        run->text = qw_arena_strdup(qw_document_builder_arena(builder),
                                    ref->run->text);
        if (run->text == NULL) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        run->style.font_name =
            qw_arena_strdup(qw_document_builder_arena(builder),
                            ref->run->font_name);
        run->style.font_size = ref->run->font_size;
        run->style.color = ref->run->color;
        run->has_bbox = 1;
        run->bbox = ref->bbox;
    }
    return QW_STATUS_OK;
}

static int qw_layout_page_to_flow(QwLayoutContext *context,
                                  const QwFixedPage *page, size_t page_index,
                                  QwDocumentBuilder *builder, QwSection *section,
                                  QwLayoutStats *stats) {
    QwLine *lines;
    size_t line_count;
    size_t column_count;
    size_t index;
    QwBlock *current = NULL;
    double previous_bottom = 0.0;
    double previous_height = 0.0;

    (void)page;
    /* Lines for this page are contiguous in context->lines because pages are
     * processed one at a time. */
    lines = context->lines;
    line_count = context->line_count;
    column_count = qw_detect_columns(context, lines, line_count, page_index);
    qsort(lines, line_count, sizeof(QwLine), qw_compare_lines_reading);
    if (stats != NULL && column_count > stats->columns) {
        stats->columns = column_count;
    }

    for (index = 0; index < line_count; index++) {
        QwLine *line = &lines[index];
        int new_block = current == NULL;
        if (!new_block && line->column != lines[index - 1].column) {
            new_block = 1;
        }
        if (!new_block) {
            double gap = line->bbox.y0 - previous_bottom;
            double reference =
                qw_max(previous_height, qw_line_height(line));
            if (gap > context->options.paragraph_gap_factor * reference) {
                new_block = 1;
            }
        }
        if (new_block) {
            if (current != NULL) {
                QwLink link;
                memset(&link, 0, sizeof(link));
                link.kind = QW_LINK_FLOW_TO_FIXED;
                link.flow_block_id = current->id;
                link.fixed_page = page_index;
                link.has_fixed_page = 1;
                link.bbox = current->bbox;
                link.has_bbox = 1;
                qw_document_builder_add_link(builder, &link);
            }
            current = qw_emit_block(builder, section);
            if (current == NULL) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            current->has_bbox = 1;
            current->bbox = line->bbox;
            if (stats != NULL) {
                stats->blocks++;
            }
        } else {
            if (index > 0 && line->column == lines[index - 1].column) {
                QwRun *separator = qw_block_add_run(current);
                if (separator == NULL) {
                    return QW_STATUS_ERR_OUT_OF_MEMORY;
                }
                separator->text = qw_arena_strdup(
                    qw_document_builder_arena(builder), " ");
            }
            qw_bbox_union(&current->bbox, &line->bbox);
        }
        if (qw_append_line_runs(builder, current, context, line) != QW_STATUS_OK) {
            return QW_STATUS_ERR_OUT_OF_MEMORY;
        }
        if (stats != NULL) {
            stats->lines++;
        }
        previous_bottom = line->bbox.y1;
        previous_height = qw_line_height(line);
    }

    if (current != NULL) {
        QwLink link;
        memset(&link, 0, sizeof(link));
        link.kind = QW_LINK_FLOW_TO_FIXED;
        link.flow_block_id = current->id;
        link.fixed_page = page_index;
        link.has_fixed_page = 1;
        link.bbox = current->bbox;
        link.has_bbox = 1;
        qw_document_builder_add_link(builder, &link);
    }
    return QW_STATUS_OK;
}

/* ------------------------------------------------------------ public ----- */

void qw_layout_options_init(QwLayoutOptions *options) {
    if (options == NULL) {
        return;
    }
    memset(options, 0, sizeof(*options));
    options->struct_size = sizeof(*options);
    options->line_tolerance = 0.40;
    options->paragraph_gap_factor = 0.80;
    options->column_gutter = 12.0;
    options->max_columns = 8;
    options->detect_columns = 1;
}

/* Emits flow tables and figures for the non-text fixed blocks of one page.
 * Structure is copied into the builder arena; text stays readable after the
 * source document is released. */
static int qw_layout_emit_structures(const QwDocumentBuilder *builder,
                                     QwSection *section,
                                     const QwFixedPage *page) {
    QwArena *arena = qw_document_builder_arena((QwDocumentBuilder *)builder);
    size_t block_index;
    for (block_index = 0; block_index < page->block_count; block_index++) {
        const QwFixedBlock *fixed_block = &page->blocks[block_index];
        if (fixed_block->kind == QW_FIXED_TABLE && fixed_block->has_table) {
            const QwTable *source = &fixed_block->table;
            QwBlock *block = qw_flow_section_add_block(section, QW_BLOCK_TABLE);
            size_t cell_index;
            if (block == NULL) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            if (qw_block_init_table(block, source->row_count,
                                    source->column_count,
                                    source->has_header) != QW_STATUS_OK) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            for (cell_index = 0;
                 cell_index < source->cell_count &&
                 cell_index < block->table.cell_count;
                 cell_index++) {
                const QwCell *from = &source->cells[cell_index];
                QwCell *to = &block->table.cells[cell_index];
                to->row = from->row;
                to->column = from->column;
                to->row_span = from->row_span > 0 ? from->row_span : 1;
                to->column_span = from->column_span > 0 ? from->column_span : 1;
                to->is_header = from->is_header;
                to->text = from->text != NULL
                               ? qw_arena_strdup(arena, from->text)
                               : NULL;
                to->bbox = from->bbox;
                to->has_bbox = from->has_bbox;
            }
            block->table.bbox = fixed_block->bbox;
            block->table.has_bbox = 1;
            block->table.confidence = fixed_block->confidence;
            block->table.has_confidence = fixed_block->has_confidence;
            block->confidence = fixed_block->confidence;
            block->has_confidence = fixed_block->has_confidence;
            continue;
        }
        if (fixed_block->kind == QW_FIXED_IMAGE) {
            QwBlock *block = qw_flow_section_add_block(section, QW_BLOCK_FIGURE);
            if (block == NULL) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            if (qw_block_set_figure(block, &fixed_block->image, NULL) !=
                QW_STATUS_OK) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            block->bbox = fixed_block->bbox;
            block->has_bbox = 1;
            block->confidence = fixed_block->confidence;
            block->has_confidence = fixed_block->has_confidence;
        }
    }
    return QW_STATUS_OK;
}

QwStatus qw_layout_fixed_to_flow(const QwDocument *document,
                            QwDocumentBuilder *builder,
                            const QwLayoutOptions *options, QwLayoutStats *stats,
                            QwReport *report) {
    QwLayoutContext context;
    const QwFixedView *fixed;
    QwSection *section;
    QwLayoutOptions local_options;
    size_t page_index;
    int status = QW_STATUS_OK;

    if (document == NULL || builder == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    fixed = qw_document_fixed(document);
    if (fixed == NULL) {
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    if (options != NULL) {
        local_options = *options;
    } else {
        qw_layout_options_init(&local_options);
    }

    memset(&context, 0, sizeof(context));
    context.options = local_options;
    context.report = report;
    if (stats != NULL) {
        memset(stats, 0, sizeof(*stats));
        stats->has_confidence = 1;
    }

    section = qw_builder_add_flow_section(builder);
    if (section == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }

    for (page_index = 0; page_index < fixed->page_count; page_index++) {
        size_t i;
        for (i = 0; i < context.line_count; i++) {
            free(context.lines[i].refs);
        }
        free(context.lines);
        free(context.runs);
        context.lines = NULL;
        context.runs = NULL;
        context.line_count = 0;
        context.line_capacity = 0;
        context.run_count = 0;
        context.run_capacity = 0;

        status = qw_collect_page_runs(&context, &fixed->pages[page_index],
                                      page_index);
        if (status != QW_STATUS_OK) {
            break;
        }
        status = qw_build_lines(&context);
        if (status != QW_STATUS_OK) {
            break;
        }
        if (page_index > 0) {
            if (qw_flow_section_add_block(section, QW_BLOCK_PAGE_BREAK) == NULL) {
                status = QW_STATUS_ERR_OUT_OF_MEMORY;
                break;
            }
        }
        status = qw_layout_page_to_flow(&context, &fixed->pages[page_index],
                                        page_index, builder, section, stats);
        if (status != QW_STATUS_OK) {
            break;
        }
        status = qw_layout_emit_structures(builder, section,
                                           &fixed->pages[page_index]);
        if (status != QW_STATUS_OK) {
            break;
        }
        if (stats != NULL) {
            stats->pages++;
        }
    }

    {
        size_t i;
        for (i = 0; i < context.line_count; i++) {
            free(context.lines[i].refs);
        }
        free(context.lines);
        free(context.runs);
    }

    if (status == QW_STATUS_OK && stats != NULL) {
        stats->confidence = stats->columns > 1 ? 0.70 : 0.85;
    }
    return status;
}
