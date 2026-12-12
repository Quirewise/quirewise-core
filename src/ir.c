#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/ir.h"
#include "internal.h"

/* Grow a typed vector and return the freshly appended zeroed slot. */
#define QW_PUSH(arena, vec, Type)                                              \
    do {                                                                       \
        if (qw_grow_array((arena), (void **)&(vec)->items, &(vec)->capacity,   \
                          sizeof(Type), (vec)->count + 1u) != QW_STATUS_OK) {  \
            return NULL;                                                       \
        }                                                                      \
        memset(&(vec)->items[(vec)->count], 0, sizeof(Type));                  \
    } while (0)

static int qw_push_ok(QwArena *arena, void **items, size_t *capacity,
                      size_t count, size_t item_size) {
    return qw_grow_array(arena, items, capacity, item_size, count + 1u);
}

/* ------------------------------------------------------------- builder --- */

QwDocumentBuilder *qw_document_builder_create(QwError *error) {
    QwDocumentBuilder *builder = (QwDocumentBuilder *)calloc(1, sizeof(*builder));
    if (builder == NULL) {
        qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY, "ir/out_of_memory",
                     "cannot allocate a document builder");
        return NULL;
    }
    builder->doc.arena = qw_arena_create(65536);
    if (builder->doc.arena == NULL) {
        free(builder);
        qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY, "ir/out_of_memory",
                     "cannot allocate the document arena");
        return NULL;
    }
    qw_metrics_init(&builder->doc.metrics);
    return builder;
}

void qw_document_builder_destroy(QwDocumentBuilder *builder) {
    if (builder == NULL) {
        return;
    }
    if (builder->doc.arena != NULL) {
        qw_arena_destroy(builder->doc.arena);
    }
    free(builder);
}

QwMetadata *qw_document_builder_metadata(QwDocumentBuilder *builder) {
    return builder == NULL ? NULL : &builder->doc.metadata;
}

QwArena *qw_document_builder_arena(QwDocumentBuilder *builder) {
    return builder == NULL ? NULL : builder->doc.arena;
}

QwStatus qw_document_builder_set_raw_source(QwDocumentBuilder *builder,
                                       const void *data, size_t size) {
    uint8_t *copy;
    if (builder == NULL || (data == NULL && size > 0u)) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (size == 0u) {
        builder->doc.raw_source = NULL;
        builder->doc.raw_source_size = 0u;
        return QW_STATUS_OK;
    }
    copy = (uint8_t *)qw_arena_alloc(builder->doc.arena, size, 1);
    if (copy == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    memcpy(copy, data, size);
    builder->doc.raw_source = copy;
    builder->doc.raw_source_size = size;
    return QW_STATUS_OK;
}

QwStatus qw_document_builder_set_source(QwDocumentBuilder *builder,
                                   const char *format, uint64_t size,
                                   const char *path) {
    if (builder == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    builder->doc.source.format = qw_arena_strdup(builder->doc.arena, format);
    builder->doc.source.size = size;
    builder->doc.source.path = qw_arena_strdup(builder->doc.arena, path);
    return QW_STATUS_OK;
}

QwStatus qw_document_builder_set_provenance(QwDocumentBuilder *builder,
                                       const char *reader_id,
                                       const char *reader_version,
                                       const char *options_hash,
                                       double confidence, int has_confidence) {
    if (builder == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    builder->reader_id = qw_arena_strdup(builder->doc.arena, reader_id);
    builder->reader_version = qw_arena_strdup(builder->doc.arena, reader_version);
    builder->provenance_options_hash =
        qw_arena_strdup(builder->doc.arena, options_hash);
    builder->provenance_confidence = confidence;
    builder->has_provenance_confidence = has_confidence ? 1 : 0;
    builder->provenance_set = 1;
    return QW_STATUS_OK;
}

QwStatus qw_document_builder_set_provenance_confidence(
    QwDocumentBuilder *builder, double confidence, int has_confidence) {
    if (builder == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    builder->provenance_confidence = confidence;
    builder->has_provenance_confidence = has_confidence ? 1 : 0;
    builder->provenance_set = 1;
    return QW_STATUS_OK;
}

QwStatus qw_document_builder_add_provenance_range(QwDocumentBuilder *builder,
                                             uint64_t offset, uint64_t size) {
    QwByteRange *range;
    if (builder == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (qw_push_ok(builder->doc.arena, (void **)&builder->ranges.items,
                   &builder->ranges.capacity, builder->ranges.count,
                   sizeof(QwByteRange)) != QW_STATUS_OK) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    range = &builder->ranges.items[builder->ranges.count++];
    range->offset = offset;
    range->size = size;
    return QW_STATUS_OK;
}

void qw_document_builder_set_fingerprint(QwDocumentBuilder *builder,
                                         const char *source_sha256,
                                         const char *options_hash) {
    if (builder == NULL) {
        return;
    }
    builder->source_sha256 =
        qw_arena_strdup(builder->doc.arena, source_sha256);
    builder->options_hash = qw_arena_strdup(builder->doc.arena, options_hash);
}

QwStatus qw_document_builder_set_id(QwDocumentBuilder *builder, const char *id) {
    if (builder == NULL || id == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    builder->explicit_id = qw_arena_strdup(builder->doc.arena, id);
    return builder->explicit_id == NULL ? QW_STATUS_ERR_OUT_OF_MEMORY
                                        : QW_STATUS_OK;
}

int qw_builder_add_warning_internal(QwDocumentBuilder *builder,
                                    const char *code, const char *message,
                                    const char *location) {
    QwWarning *warning;
    if (builder == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (qw_push_ok(builder->doc.arena, (void **)&builder->warnings.items,
                   &builder->warnings.capacity, builder->warnings.count,
                   sizeof(QwWarning)) != QW_STATUS_OK) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    warning = &builder->warnings.items[builder->warnings.count++];
    warning->code = qw_arena_strdup(builder->doc.arena, code);
    warning->message = qw_arena_strdup(builder->doc.arena, message);
    warning->location = qw_arena_strdup(builder->doc.arena, location);
    builder->doc.metrics.warnings++;
    return QW_STATUS_OK;
}

QwStatus qw_document_builder_add_warning(QwDocumentBuilder *builder,
                                    const char *code, const char *message,
                                    const char *location) {
    return qw_builder_add_warning_internal(builder, code, message, location);
}

int qw_builder_add_loss_internal(QwDocumentBuilder *builder,
                                 QwLossFeature feature,
                                 QwLossSeverity severity, const char *detail) {
    QwLoss *loss;
    if (builder == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (qw_push_ok(builder->doc.arena, (void **)&builder->losses.items,
                   &builder->losses.capacity, builder->losses.count,
                   sizeof(QwLoss)) != QW_STATUS_OK) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    loss = &builder->losses.items[builder->losses.count++];
    loss->feature = feature;
    loss->severity = severity;
    loss->detail = qw_arena_strdup(builder->doc.arena, detail);
    builder->doc.metrics.losses++;
    return QW_STATUS_OK;
}

QwStatus qw_document_builder_add_loss(QwDocumentBuilder *builder,
                                 QwLossFeature feature,
                                 QwLossSeverity severity, const char *detail) {
    return qw_builder_add_loss_internal(builder, feature, severity, detail);
}

void qw_builder_adopt_report(QwDocumentBuilder *builder, const QwReport *report) {
    size_t i;
    if (builder == NULL || report == NULL) {
        return;
    }
    for (i = 0; i < report->warnings.count; i++) {
        qw_builder_add_warning_internal(builder, report->warnings.items[i].code,
                                        report->warnings.items[i].message,
                                        report->warnings.items[i].location);
    }
    for (i = 0; i < report->losses.count; i++) {
        qw_builder_add_loss_internal(builder, report->losses.items[i].feature,
                                     report->losses.items[i].severity,
                                     report->losses.items[i].detail);
    }
}

QwStatus qw_document_builder_add_link(QwDocumentBuilder *builder,
                                 const QwLink *link) {
    QwLink *copy;
    if (builder == NULL || link == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (qw_push_ok(builder->doc.arena, (void **)&builder->links.items,
                   &builder->links.capacity, builder->links.count,
                   sizeof(QwLink)) != QW_STATUS_OK) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    copy = &builder->links.items[builder->links.count++];
    *copy = *link;
    copy->flow_block_id =
        qw_arena_strdup(builder->doc.arena, link->flow_block_id);
    copy->sheet_name = qw_arena_strdup(builder->doc.arena, link->sheet_name);
    return QW_STATUS_OK;
}

QwStatus qw_document_builder_enable_view(QwDocumentBuilder *builder,
                                    QwViewKind kind) {
    if (builder == NULL || kind > QW_VIEW_SHEET) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    builder->doc.view_mask |= QW_VIEW_MASK(kind);
    return QW_STATUS_OK;
}

/* ---------------------------------------------------------------- flow --- */

QwSection *qw_builder_add_flow_section(QwDocumentBuilder *builder) {
    QwSectionBox *box;
    if (builder == NULL) {
        return NULL;
    }
    builder->doc.view_mask |= QW_VIEW_MASK(QW_VIEW_FLOW);
    if (qw_push_ok(builder->doc.arena, (void **)&builder->sections.items,
                   &builder->sections.capacity, builder->sections.count,
                   sizeof(QwSectionBox)) != QW_STATUS_OK) {
        return NULL;
    }
    box = &builder->sections.items[builder->sections.count];
    memset(box, 0, sizeof(*box));
    box->owner = builder;
    box->section.id = qw_arena_printf(builder->doc.arena, "flow:section:%zu",
                                      builder->sections.count);
    builder->sections.count++;
    return &box->section;
}

QwBlock *qw_flow_section_add_block(QwSection *section, QwBlockKind kind) {
    QwSectionBox *box;
    QwBlockBox *block;
    if (section == NULL || kind > QW_BLOCK_PAGE_BREAK) {
        return NULL;
    }
    box = (QwSectionBox *)section;
    if (box->owner == NULL) {
        return NULL;
    }
    if (qw_push_ok(box->owner->doc.arena, (void **)&box->blocks.items,
                   &box->blocks.capacity, box->blocks.count,
                   sizeof(QwBlockBox)) != QW_STATUS_OK) {
        return NULL;
    }
    block = &box->blocks.items[box->blocks.count];
    memset(block, 0, sizeof(*block));
    block->owner = box->owner;
    block->block.kind = kind;
    block->block.list.level = 1;
    block->block.list.ordinal = 1;
    block->block.id = qw_arena_printf(box->owner->doc.arena, "flow:block:%zu",
                                      box->owner->flow_block_counter++);
    box->blocks.count++;
    section->blocks = NULL;
    section->block_count = box->blocks.count;
    return &block->block;
}

QwRun *qw_block_add_run(QwBlock *block) {
    QwBlockBox *box;
    QwRun *run;
    if (block == NULL) {
        return NULL;
    }
    box = (QwBlockBox *)block;
    if (box->owner == NULL) {
        return NULL;
    }
    if (qw_push_ok(box->owner->doc.arena, (void **)&box->runs.items,
                   &box->runs.capacity, box->runs.count,
                   sizeof(QwRun)) != QW_STATUS_OK) {
        return NULL;
    }
    run = &box->runs.items[box->runs.count++];
    memset(run, 0, sizeof(*run));
    block->runs = box->runs.items;
    block->run_count = box->runs.count;
    return run;
}

/* --------------------------------------------------------------- fixed --- */

QwFixedPage *qw_builder_add_fixed_page(QwDocumentBuilder *builder,
                                       double width, double height,
                                       int rotation) {
    QwFixedPageBox *box;
    if (builder == NULL) {
        return NULL;
    }
    builder->doc.view_mask |= QW_VIEW_MASK(QW_VIEW_FIXED);
    if (qw_push_ok(builder->doc.arena, (void **)&builder->pages.items,
                   &builder->pages.capacity, builder->pages.count,
                   sizeof(QwFixedPageBox)) != QW_STATUS_OK) {
        return NULL;
    }
    box = &builder->pages.items[builder->pages.count];
    memset(box, 0, sizeof(*box));
    box->owner = builder;
    box->page.index = builder->pages.count;
    box->page.width = width;
    box->page.height = height;
    box->page.rotation = rotation;
    builder->pages.count++;
    return &box->page;
}

QwStatus qw_fixed_page_reserve_blocks(QwFixedPage *page, size_t count) {
    QwFixedPageBox *box;
    if (page == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    box = (QwFixedPageBox *)page;
    if (box->owner == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (getenv("QW_ARENA_STATS") != NULL) {
        fprintf(stderr, "RESERVE page=%zu count=%zu capacity=%zu\n",
                page->index, count, box->blocks.capacity);
    }
    if (count <= box->blocks.capacity) {
        return QW_STATUS_OK;
    }
    return (QwStatus)qw_grow_array(box->owner->doc.arena,
                                   (void **)&box->blocks.items,
                                   &box->blocks.capacity,
                                   sizeof(QwFixedBlockBox), count);
}

QwFixedBlock *qw_fixed_page_add_block(QwFixedPage *page,
                                      QwFixedBlockKind kind) {
    QwFixedPageBox *box;
    QwFixedBlockBox *block;
    if (page == NULL || kind > QW_FIXED_TABLE) {
        return NULL;
    }
    box = (QwFixedPageBox *)page;
    if (box->owner == NULL) {
        return NULL;
    }
    if (qw_push_ok(box->owner->doc.arena, (void **)&box->blocks.items,
                   &box->blocks.capacity, box->blocks.count,
                   sizeof(QwFixedBlockBox)) != QW_STATUS_OK) {
        return NULL;
    }
    block = &box->blocks.items[box->blocks.count];
    memset(block, 0, sizeof(*block));
    block->owner = box->owner;
    block->block.kind = kind;
    block->block.id = qw_arena_printf(box->owner->doc.arena,
                                      "fixed:page:%zu:block:%zu", page->index,
                                      box->block_counter++);
    box->blocks.count++;
    page->blocks = NULL;
    page->block_count = box->blocks.count;
    return &block->block;
}

QwFixedTextRun *qw_fixed_block_add_text_run(QwFixedBlock *block) {
    QwFixedBlockBox *box;
    QwFixedTextRun *run;
    if (block == NULL) {
        return NULL;
    }
    box = (QwFixedBlockBox *)block;
    if (box->owner == NULL) {
        return NULL;
    }
    if (qw_push_ok(box->owner->doc.arena, (void **)&box->runs.items,
                   &box->runs.capacity, box->runs.count,
                   sizeof(QwFixedTextRun)) != QW_STATUS_OK) {
        return NULL;
    }
    run = &box->runs.items[box->runs.count++];
    memset(run, 0, sizeof(*run));
    block->text_runs = box->runs.items;
    block->text_run_count = box->runs.count;
    return run;
}

QwStatus qw_fixed_page_set_reading_order(QwFixedPage *page, const size_t *order,
                                    size_t count, double confidence,
                                    int has_confidence) {
    QwFixedPageBox *box;
    size_t *copy;
    if (page == NULL || (order == NULL && count > 0)) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    box = (QwFixedPageBox *)page;
    if (box->owner == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    copy = (size_t *)qw_arena_alloc(box->owner->doc.arena,
                                    (count ? count : 1u) * sizeof(size_t),
                                    sizeof(size_t));
    if (copy == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    if (count > 0) {
        memcpy(copy, order, count * sizeof(size_t));
    }
    page->reading_order = copy;
    page->reading_order_count = count;
    page->reading_order_confidence = confidence;
    page->has_reading_order_confidence = has_confidence ? 1 : 0;
    return QW_STATUS_OK;
}

/* -------------------------------------------------------- presentation --- */

QwSlide *qw_builder_add_slide(QwDocumentBuilder *builder, double width,
                              double height) {
    QwSlideBox *box;
    if (builder == NULL) {
        return NULL;
    }
    builder->doc.view_mask |= QW_VIEW_MASK(QW_VIEW_PRESENTATION);
    if (qw_push_ok(builder->doc.arena, (void **)&builder->slides.items,
                   &builder->slides.capacity, builder->slides.count,
                   sizeof(QwSlideBox)) != QW_STATUS_OK) {
        return NULL;
    }
    box = &builder->slides.items[builder->slides.count];
    memset(box, 0, sizeof(*box));
    box->owner = builder;
    box->slide.index = builder->slides.count;
    box->slide.width = width;
    box->slide.height = height;
    builder->slides.count++;
    return &box->slide;
}

QwShape *qw_slide_add_shape(QwSlide *slide, QwShapeKind kind) {
    QwSlideBox *box;
    QwShapeBox *shape;
    if (slide == NULL || kind > QW_SHAPE_PATH) {
        return NULL;
    }
    box = (QwSlideBox *)slide;
    if (box->owner == NULL) {
        return NULL;
    }
    if (qw_push_ok(box->owner->doc.arena, (void **)&box->shapes.items,
                   &box->shapes.capacity, box->shapes.count,
                   sizeof(QwShapeBox)) != QW_STATUS_OK) {
        return NULL;
    }
    shape = &box->shapes.items[box->shapes.count];
    memset(shape, 0, sizeof(*shape));
    shape->owner = box->owner;
    shape->shape.kind = kind;
    shape->shape.id = qw_arena_printf(box->owner->doc.arena,
                                      "slide:%zu:shape:%zu", slide->index,
                                      box->shape_counter++);
    box->shapes.count++;
    slide->shapes = NULL;
    slide->shape_count = box->shapes.count;
    return &shape->shape;
}

QwRun *qw_shape_add_run(QwShape *shape) {
    QwShapeBox *box;
    QwRun *run;
    if (shape == NULL) {
        return NULL;
    }
    box = (QwShapeBox *)shape;
    if (box->owner == NULL) {
        return NULL;
    }
    if (qw_push_ok(box->owner->doc.arena, (void **)&box->runs.items,
                   &box->runs.capacity, box->runs.count,
                   sizeof(QwRun)) != QW_STATUS_OK) {
        return NULL;
    }
    run = &box->runs.items[box->runs.count++];
    memset(run, 0, sizeof(*run));
    shape->runs = box->runs.items;
    shape->run_count = box->runs.count;
    return run;
}

/* --------------------------------------------------------------- sheet --- */

QwWorksheet *qw_builder_add_worksheet(QwDocumentBuilder *builder,
                                      const char *name) {
    QwWorksheetBox *box;
    if (builder == NULL) {
        return NULL;
    }
    builder->doc.view_mask |= QW_VIEW_MASK(QW_VIEW_SHEET);
    if (qw_push_ok(builder->doc.arena, (void **)&builder->worksheets.items,
                   &builder->worksheets.capacity, builder->worksheets.count,
                   sizeof(QwWorksheetBox)) != QW_STATUS_OK) {
        return NULL;
    }
    box = &builder->worksheets.items[builder->worksheets.count];
    memset(box, 0, sizeof(*box));
    box->owner = builder;
    box->sheet.name = qw_arena_strdup(builder->doc.arena, name);
    builder->worksheets.count++;
    return &box->sheet;
}

QwSheetCell *qw_worksheet_add_cell(QwWorksheet *worksheet, size_t row,
                                   size_t column) {
    QwWorksheetBox *box;
    QwSheetCell *cell;
    if (worksheet == NULL) {
        return NULL;
    }
    box = (QwWorksheetBox *)worksheet;
    if (box->owner == NULL) {
        return NULL;
    }
    if (qw_push_ok(box->owner->doc.arena, (void **)&box->cells.items,
                   &box->cells.capacity, box->cells.count,
                   sizeof(QwSheetCell)) != QW_STATUS_OK) {
        return NULL;
    }
    cell = &box->cells.items[box->cells.count++];
    memset(cell, 0, sizeof(*cell));
    cell->row = row;
    cell->column = column;
    cell->row_span = 1;
    cell->column_span = 1;
    worksheet->cells = box->cells.items;
    worksheet->cell_count = box->cells.count;
    if (row + 1u > worksheet->row_count) {
        worksheet->row_count = row + 1u;
    }
    if (column + 1u > worksheet->column_count) {
        worksheet->column_count = column + 1u;
    }
    return cell;
}

QwStatus qw_worksheet_add_merge(QwWorksheet *worksheet, QwCellRange range) {
    QwWorksheetBox *box;
    QwCellRange *merge;
    if (worksheet == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    box = (QwWorksheetBox *)worksheet;
    if (box->owner == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (qw_push_ok(box->owner->doc.arena, (void **)&box->merges.items,
                   &box->merges.capacity, box->merges.count,
                   sizeof(QwCellRange)) != QW_STATUS_OK) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    merge = &box->merges.items[box->merges.count++];
    *merge = range;
    worksheet->merges = box->merges.items;
    worksheet->merge_count = box->merges.count;
    return QW_STATUS_OK;
}

/* ------------------------------------------------------------- payload --- */

QwStatus qw_block_init_table(QwBlock *block, size_t rows, size_t columns,
                        int has_header) {
    QwBlockBox *box;
    QwCell *cells;
    size_t row;
    size_t column;

    if (block == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    box = (QwBlockBox *)block;
    if (box->owner == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    block->table.row_count = rows;
    block->table.column_count = columns;
    block->table.has_header = has_header ? 1 : 0;
    block->table.cells = NULL;
    block->table.cell_count = 0;
    if (rows == 0 || columns == 0) {
        return QW_STATUS_OK;
    }
    if (rows > SIZE_MAX / columns || rows * columns > SIZE_MAX / sizeof(QwCell)) {
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    cells = (QwCell *)qw_arena_zalloc(box->owner->doc.arena,
                                      rows * columns * sizeof(QwCell),
                                      sizeof(void *));
    if (cells == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    for (row = 0; row < rows; row++) {
        for (column = 0; column < columns; column++) {
            QwCell *cell = &cells[row * columns + column];
            cell->row = row;
            cell->column = column;
            cell->row_span = 1;
            cell->column_span = 1;
        }
    }
    block->table.cells = cells;
    block->table.cell_count = rows * columns;
    return QW_STATUS_OK;
}

QwCell *qw_table_cell(QwBlock *block, size_t row, size_t column) {
    QwTable *table;
    if (block == NULL) {
        return NULL;
    }
    table = &block->table;
    if (row >= table->row_count || column >= table->column_count ||
        table->cells == NULL) {
        return NULL;
    }
    return &table->cells[row * table->column_count + column];
}

QwStatus qw_block_set_figure(QwBlock *block, const QwImage *image,
                        const char *caption) {
    QwBlockBox *box;
    QwImage *target;
    if (block == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    box = (QwBlockBox *)block;
    if (box->owner == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    target = &block->figure.image;
    memset(target, 0, sizeof(*target));
    if (image != NULL) {
        target->media_type = qw_arena_strdup(box->owner->doc.arena,
                                             image->media_type);
        target->name = qw_arena_strdup(box->owner->doc.arena, image->name);
        target->href = qw_arena_strdup(box->owner->doc.arena, image->href);
        target->alt = qw_arena_strdup(box->owner->doc.arena, image->alt);
        target->pixel_width = image->pixel_width;
        target->pixel_height = image->pixel_height;
        if (image->data != NULL && image->size > 0) {
            uint8_t *copy = (uint8_t *)qw_arena_alloc(box->owner->doc.arena,
                                                      image->size, 1);
            if (copy == NULL) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            memcpy(copy, image->data, image->size);
            target->data = copy;
            target->size = image->size;
        }
    }
    block->figure.caption =
        qw_arena_strdup(box->owner->doc.arena, caption);
    return QW_STATUS_OK;
}

/* -------------------------------------------------------------- finish --- */

static int qw_finalize_sections(QwDocumentBuilder *builder) {
    size_t count = builder->sections.count;
    QwSection *sections;
    size_t i;

    builder->doc.flow.sections = NULL;
    builder->doc.flow.section_count = 0;
    if (count == 0) {
        return QW_STATUS_OK;
    }
    sections = (QwSection *)qw_arena_zalloc(
        builder->doc.arena, count * sizeof(QwSection), sizeof(void *));
    if (sections == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    for (i = 0; i < count; i++) {
        QwSectionBox *box = &builder->sections.items[i];
        size_t block_count = box->blocks.count;
        sections[i].id = box->section.id;
        sections[i].block_count = block_count;
        if (block_count > 0) {
            QwBlock *blocks = (QwBlock *)qw_arena_zalloc(
                builder->doc.arena, block_count * sizeof(QwBlock),
                sizeof(void *));
            size_t j;
            if (blocks == NULL) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            for (j = 0; j < block_count; j++) {
                blocks[j] = box->blocks.items[j].block;
            }
            sections[i].blocks = blocks;
        }
    }
    builder->doc.flow.sections = sections;
    builder->doc.flow.section_count = count;
    return QW_STATUS_OK;
}

static int qw_finalize_pages(QwDocumentBuilder *builder) {
    size_t count = builder->pages.count;
    QwFixedPage *pages;
    size_t i;

    builder->doc.fixed.pages = NULL;
    builder->doc.fixed.page_count = 0;
    if (count == 0) {
        return QW_STATUS_OK;
    }
    pages = (QwFixedPage *)qw_arena_zalloc(
        builder->doc.arena, count * sizeof(QwFixedPage), sizeof(void *));
    if (pages == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    for (i = 0; i < count; i++) {
        QwFixedPageBox *box = &builder->pages.items[i];
        size_t block_count = box->blocks.count;
        pages[i] = box->page;
        pages[i].blocks = NULL;
        pages[i].block_count = block_count;
        if (block_count > 0) {
            QwFixedBlock *blocks = (QwFixedBlock *)qw_arena_zalloc(
                builder->doc.arena, block_count * sizeof(QwFixedBlock),
                sizeof(void *));
            size_t j;
            if (blocks == NULL) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            for (j = 0; j < block_count; j++) {
                blocks[j] = box->blocks.items[j].block;
            }
            pages[i].blocks = blocks;
        }
    }
    builder->doc.fixed.pages = pages;
    builder->doc.fixed.page_count = count;
    return QW_STATUS_OK;
}

static int qw_finalize_slides(QwDocumentBuilder *builder) {
    size_t count = builder->slides.count;
    QwSlide *slides;
    size_t i;

    builder->doc.presentation.slides = NULL;
    builder->doc.presentation.slide_count = 0;
    if (count == 0) {
        return QW_STATUS_OK;
    }
    slides = (QwSlide *)qw_arena_zalloc(
        builder->doc.arena, count * sizeof(QwSlide), sizeof(void *));
    if (slides == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    for (i = 0; i < count; i++) {
        QwSlideBox *box = &builder->slides.items[i];
        size_t shape_count = box->shapes.count;
        slides[i] = box->slide;
        slides[i].shapes = NULL;
        slides[i].shape_count = shape_count;
        if (shape_count > 0) {
            QwShape *shapes = (QwShape *)qw_arena_zalloc(
                builder->doc.arena, shape_count * sizeof(QwShape),
                sizeof(void *));
            size_t j;
            if (shapes == NULL) {
                return QW_STATUS_ERR_OUT_OF_MEMORY;
            }
            for (j = 0; j < shape_count; j++) {
                shapes[j] = box->shapes.items[j].shape;
            }
            slides[i].shapes = shapes;
        }
    }
    builder->doc.presentation.slides = slides;
    builder->doc.presentation.slide_count = count;
    return QW_STATUS_OK;
}

static int qw_finalize_worksheets(QwDocumentBuilder *builder) {
    size_t count = builder->worksheets.count;
    QwWorksheet *sheets;
    size_t i;

    builder->doc.sheet.worksheets = NULL;
    builder->doc.sheet.worksheet_count = 0;
    if (count == 0) {
        return QW_STATUS_OK;
    }
    sheets = (QwWorksheet *)qw_arena_zalloc(
        builder->doc.arena, count * sizeof(QwWorksheet), sizeof(void *));
    if (sheets == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    for (i = 0; i < count; i++) {
        QwWorksheetBox *box = &builder->worksheets.items[i];
        sheets[i] = box->sheet;
        sheets[i].cells = box->cells.items;
        sheets[i].cell_count = box->cells.count;
        sheets[i].merges = box->merges.items;
        sheets[i].merge_count = box->merges.count;
    }
    builder->doc.sheet.worksheets = sheets;
    builder->doc.sheet.worksheet_count = count;
    return QW_STATUS_OK;
}

static char *qw_compute_id(QwDocumentBuilder *builder) {
    QwSha256Ctx ctx;
    const char *source = builder->source_sha256 != NULL ? builder->source_sha256 : "";
    const char *options = builder->options_hash != NULL ? builder->options_hash : "";
    char separator = '\0';
    char hex[65];

    qw_sha256_init(&ctx);
    qw_sha256_update(&ctx, source, strlen(source));
    qw_sha256_update(&ctx, &separator, 1u);
    qw_sha256_update(&ctx, options, strlen(options));
    qw_sha256_hex_from_ctx(&ctx, hex);
    return qw_arena_printf(builder->doc.arena, "sha256:%s", hex);
}

QwDocument *qw_document_builder_finish(QwDocumentBuilder *builder,
                                       QwError *error) {
    QwDocument *document;

    if (builder == NULL) {
        qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT, "ir/invalid_builder",
                     "document builder is null");
        return NULL;
    }
    if (builder->finalized) {
        qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT, "ir/finalized",
                     "document builder was already finished");
        return NULL;
    }

    if (qw_finalize_sections(builder) != QW_STATUS_OK ||
        qw_finalize_pages(builder) != QW_STATUS_OK ||
        qw_finalize_slides(builder) != QW_STATUS_OK ||
        qw_finalize_worksheets(builder) != QW_STATUS_OK) {
        qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY, "ir/out_of_memory",
                     "cannot finalize the document views");
        return NULL;
    }

    if (builder->explicit_id != NULL) {
        builder->doc.id = builder->explicit_id;
    } else {
        builder->doc.id = qw_compute_id(builder);
    }
    if (builder->doc.id == NULL) {
        qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY, "ir/out_of_memory",
                     "cannot compute the document id");
        return NULL;
    }

    if (builder->provenance_set) {
        builder->doc.provenance.reader_id = builder->reader_id;
        builder->doc.provenance.reader_version = builder->reader_version;
        builder->doc.provenance.options_hash = builder->provenance_options_hash;
        builder->doc.provenance.confidence = builder->provenance_confidence;
        builder->doc.provenance.has_confidence =
            builder->has_provenance_confidence;
        builder->doc.provenance.ranges = builder->ranges.items;
        builder->doc.provenance.range_count = builder->ranges.count;
    }

    builder->doc.links = builder->links.items;
    builder->doc.link_count = builder->links.count;
    builder->doc.warnings = builder->warnings.items;
    builder->doc.warning_count = builder->warnings.count;
    builder->doc.losses = builder->losses.items;
    builder->doc.loss_count = builder->losses.count;

    if (builder->doc.source.sha256 == NULL && builder->source_sha256 != NULL) {
        builder->doc.source.sha256 = builder->source_sha256;
    }

    if (!builder->doc.metadata.has_page_count) {
        if (builder->doc.view_mask & QW_VIEW_MASK(QW_VIEW_FIXED)) {
            builder->doc.metadata.page_count = builder->doc.fixed.page_count;
            builder->doc.metadata.has_page_count = 1;
        } else if (builder->doc.view_mask &
                   QW_VIEW_MASK(QW_VIEW_PRESENTATION)) {
            builder->doc.metadata.page_count =
                builder->doc.presentation.slide_count;
            builder->doc.metadata.has_page_count = 1;
        }
    }

    builder->doc.metrics.peak_memory = qw_arena_bytes(builder->doc.arena);
    {
        size_t page_index;
        size_t block_index;
        size_t section_index;
        size_t sheet_index;
        size_t slide_index;
        if (builder->doc.view_mask & QW_VIEW_MASK(QW_VIEW_FIXED)) {
            builder->doc.metrics.pages += builder->doc.fixed.page_count;
            for (page_index = 0; page_index < builder->doc.fixed.page_count;
                 page_index++) {
                const QwFixedPage *page = &builder->doc.fixed.pages[page_index];
                builder->doc.metrics.blocks += page->block_count;
                for (block_index = 0; block_index < page->block_count;
                     block_index++) {
                    builder->doc.metrics.runs +=
                        page->blocks[block_index].text_run_count;
                }
            }
        }
        if (builder->doc.view_mask & QW_VIEW_MASK(QW_VIEW_PRESENTATION)) {
            if (builder->doc.metrics.pages == 0) {
                builder->doc.metrics.pages =
                    builder->doc.presentation.slide_count;
            }
            for (slide_index = 0;
                 slide_index < builder->doc.presentation.slide_count;
                 slide_index++) {
                const QwSlide *slide =
                    &builder->doc.presentation.slides[slide_index];
                builder->doc.metrics.blocks += slide->shape_count;
                for (block_index = 0; block_index < slide->shape_count;
                     block_index++) {
                    builder->doc.metrics.runs +=
                        slide->shapes[block_index].run_count;
                }
            }
        }
        if (builder->doc.view_mask & QW_VIEW_MASK(QW_VIEW_FLOW)) {
            for (section_index = 0;
                 section_index < builder->doc.flow.section_count;
                 section_index++) {
                const QwSection *section =
                    &builder->doc.flow.sections[section_index];
                builder->doc.metrics.blocks += section->block_count;
                for (block_index = 0; block_index < section->block_count;
                     block_index++) {
                    builder->doc.metrics.runs +=
                        section->blocks[block_index].run_count;
                }
            }
        }
        if (builder->doc.view_mask & QW_VIEW_MASK(QW_VIEW_SHEET)) {
            for (sheet_index = 0;
                 sheet_index < builder->doc.sheet.worksheet_count;
                 sheet_index++) {
                builder->doc.metrics.blocks +=
                    builder->doc.sheet.worksheets[sheet_index].cell_count;
            }
        }
    }
    builder->finalized = 1;

    document = (QwDocument *)calloc(1, sizeof(QwDocument));
    if (document == NULL) {
        qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY, "ir/out_of_memory",
                     "cannot allocate the finished document");
        return NULL;
    }
    *document = builder->doc;
    free(builder);
    return document;
}

/* ----------------------------------------------------------- accessors --- */

const QwFlowView *qw_document_flow(const QwDocument *document) {
    if (document == NULL || (document->view_mask & QW_VIEW_MASK(QW_VIEW_FLOW)) == 0) {
        return NULL;
    }
    return &document->flow;
}

const QwFixedView *qw_document_fixed(const QwDocument *document) {
    if (document == NULL ||
        (document->view_mask & QW_VIEW_MASK(QW_VIEW_FIXED)) == 0) {
        return NULL;
    }
    return &document->fixed;
}

const QwPresentationView *qw_document_presentation(const QwDocument *document) {
    if (document == NULL ||
        (document->view_mask & QW_VIEW_MASK(QW_VIEW_PRESENTATION)) == 0) {
        return NULL;
    }
    return &document->presentation;
}

const QwSheetView *qw_document_sheet(const QwDocument *document) {
    if (document == NULL || (document->view_mask & QW_VIEW_MASK(QW_VIEW_SHEET)) == 0) {
        return NULL;
    }
    return &document->sheet;
}

const QwSourceInfo *qw_document_source(const QwDocument *document) {
    return document == NULL ? NULL : &document->source;
}

int qw_document_raw_source(const QwDocument *document, const uint8_t **data,
                           size_t *size) {
    if (document == NULL || document->raw_source == NULL ||
        document->raw_source_size == 0u) {
        return 0;
    }
    if (data != NULL) {
        *data = document->raw_source;
    }
    if (size != NULL) {
        *size = document->raw_source_size;
    }
    return 1;
}

const QwMetadata *qw_document_metadata(const QwDocument *document) {
    return document == NULL ? NULL : &document->metadata;
}

const QwProvenance *qw_document_provenance(const QwDocument *document) {
    return document == NULL ? NULL : &document->provenance;
}

const QwLink *qw_document_links(const QwDocument *document, size_t *count) {
    if (count != NULL) {
        *count = document == NULL ? 0 : document->link_count;
    }
    return document == NULL ? NULL : document->links;
}

const QwWarning *qw_document_warnings(const QwDocument *document,
                                      size_t *count) {
    if (count != NULL) {
        *count = document == NULL ? 0 : document->warning_count;
    }
    return document == NULL ? NULL : document->warnings;
}

const QwLoss *qw_document_losses(const QwDocument *document, size_t *count) {
    if (count != NULL) {
        *count = document == NULL ? 0 : document->loss_count;
    }
    return document == NULL ? NULL : document->losses;
}

const char *qw_document_id(const QwDocument *document) {
    return document == NULL ? NULL : document->id;
}

const char *qw_document_schema_version(const QwDocument *document) {
    (void)document;
    return QW_IR_SCHEMA_VERSION;
}

uint32_t qw_document_view_mask(const QwDocument *document) {
    return document == NULL ? 0 : document->view_mask;
}

size_t qw_document_view_count(const QwDocument *document) {
    uint32_t mask = qw_document_view_mask(document);
    size_t count = 0;
    int kind;
    for (kind = 0; kind <= QW_VIEW_SHEET; kind++) {
        if (mask & QW_VIEW_MASK((QwViewKind)kind)) {
            count++;
        }
    }
    return count;
}

QwViewKind qw_document_view_kind(const QwDocument *document, size_t index) {
    uint32_t mask = qw_document_view_mask(document);
    int kind;
    for (kind = 0; kind <= QW_VIEW_SHEET; kind++) {
        if (mask & QW_VIEW_MASK((QwViewKind)kind)) {
            if (index == 0) {
                return (QwViewKind)kind;
            }
            index--;
        }
    }
    return QW_VIEW_FLOW;
}

void qw_document_metrics(const QwDocument *document, QwMetrics *metrics) {
    if (metrics == NULL) {
        return;
    }
    if (document == NULL) {
        qw_metrics_init(metrics);
        return;
    }
    *metrics = document->metrics;
}

size_t qw_document_bytes(const QwDocument *document) {
    return document == NULL ? 0 : qw_arena_bytes(document->arena);
}

QwArena *qw_document_arena(const QwDocument *document) {
    return document == NULL ? NULL : document->arena;
}

void qw_document_free(QwDocument *document) {
    if (document == NULL) {
        return;
    }
    if (document->arena != NULL) {
        qw_arena_destroy(document->arena);
    }
    free(document);
}

/* ----------------------------------------------------------- iterators --- */

QwStatus qw_flow_blocks(const QwDocument *document, QwBlockIter *iter) {
    if (document == NULL || iter == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (qw_document_flow(document) == NULL) {
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    iter->section = 0;
    iter->block = 0;
    return QW_STATUS_OK;
}

const QwBlock *qw_flow_block_next(const QwDocument *document,
                                  QwBlockIter *iter) {
    const QwFlowView *flow;
    if (document == NULL || iter == NULL) {
        return NULL;
    }
    flow = qw_document_flow(document);
    if (flow == NULL) {
        return NULL;
    }
    while (iter->section < flow->section_count) {
        const QwSection *section = &flow->sections[iter->section];
        if (iter->block < section->block_count) {
            return &section->blocks[iter->block++];
        }
        iter->section++;
        iter->block = 0;
    }
    return NULL;
}

QwStatus qw_fixed_pages(const QwDocument *document, QwPageIter *iter) {
    if (document == NULL || iter == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (qw_document_fixed(document) == NULL) {
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    iter->page = 0;
    return QW_STATUS_OK;
}

const QwFixedPage *qw_fixed_page_next(const QwDocument *document,
                                      QwPageIter *iter) {
    const QwFixedView *fixed;
    if (document == NULL || iter == NULL) {
        return NULL;
    }
    fixed = qw_document_fixed(document);
    if (fixed == NULL || iter->page >= fixed->page_count) {
        return NULL;
    }
    return &fixed->pages[iter->page++];
}

QwStatus qw_presentation_slides(const QwDocument *document, QwSlideIter *iter) {
    if (document == NULL || iter == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (qw_document_presentation(document) == NULL) {
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    iter->slide = 0;
    return QW_STATUS_OK;
}

const QwSlide *qw_slide_next(const QwDocument *document, QwSlideIter *iter) {
    const QwPresentationView *presentation;
    if (document == NULL || iter == NULL) {
        return NULL;
    }
    presentation = qw_document_presentation(document);
    if (presentation == NULL || iter->slide >= presentation->slide_count) {
        return NULL;
    }
    return &presentation->slides[iter->slide++];
}

QwStatus qw_sheet_sheets(const QwDocument *document, QwSheetIter *iter) {
    if (document == NULL || iter == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (qw_document_sheet(document) == NULL) {
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    iter->sheet = 0;
    return QW_STATUS_OK;
}

const QwWorksheet *qw_sheet_next(const QwDocument *document, QwSheetIter *iter) {
    const QwSheetView *sheet;
    if (document == NULL || iter == NULL) {
        return NULL;
    }
    sheet = qw_document_sheet(document);
    if (sheet == NULL || iter->sheet >= sheet->worksheet_count) {
        return NULL;
    }
    return &sheet->worksheets[iter->sheet++];
}

QwViewKind qw_document_native_view(const QwDocument *document) {
    uint32_t mask = qw_document_view_mask(document);
    if (mask & QW_VIEW_MASK(QW_VIEW_FIXED)) {
        return QW_VIEW_FIXED;
    }
    if (mask & QW_VIEW_MASK(QW_VIEW_PRESENTATION)) {
        return QW_VIEW_PRESENTATION;
    }
    if (mask & QW_VIEW_MASK(QW_VIEW_SHEET)) {
        return QW_VIEW_SHEET;
    }
    return QW_VIEW_FLOW;
}
