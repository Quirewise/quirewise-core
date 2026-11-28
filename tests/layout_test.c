/* Layout and reading-order tests. */

#include <stdio.h>
#include <string.h>

#include "quirewise/core/core.h"

static int g_failures;

#define CHECK(condition)                                                        \
    do {                                                                        \
        if (!(condition)) {                                                     \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
            g_failures++;                                                       \
        }                                                                       \
    } while (0)

static void add_text_line(QwDocumentBuilder *builder, QwFixedPage *page,
                          const char *text, double x0, double y0, double x1,
                          double y1, double font_size) {
    QwFixedBlock *block = qw_fixed_page_add_block(page, QW_FIXED_TEXT);
    QwFixedTextRun *run;
    QwArena *arena = qw_document_builder_arena(builder);

    CHECK(block != NULL);
    if (block == NULL) {
        return;
    }
    block->bbox.x0 = x0;
    block->bbox.y0 = y0;
    block->bbox.x1 = x1;
    block->bbox.y1 = y1;
    run = qw_fixed_block_add_text_run(block);
    CHECK(run != NULL);
    if (run == NULL) {
        return;
    }
    run->text = qw_arena_strdup(arena, text);
    run->bbox = block->bbox;
    run->font_name = qw_arena_strdup(arena, "Test Font");
    run->font_size = font_size;
}

static QwDocument *build_fixed_document(void) {
    QwError error;
    QwDocumentBuilder *builder = qw_document_builder_create(&error);
    QwFixedPage *page;

    CHECK(builder != NULL);
    if (builder == NULL) {
        return NULL;
    }
    page = qw_builder_add_fixed_page(builder, 600.0, 800.0, 0);
    /* Two columns, three lines each, same vertical bands. */
    add_text_line(builder, page, "L1", 50, 100, 90, 112, 10);
    add_text_line(builder, page, "L2", 50, 116, 90, 128, 10);
    add_text_line(builder, page, "L3", 50, 132, 90, 144, 10);
    add_text_line(builder, page, "R1", 350, 100, 390, 112, 10);
    add_text_line(builder, page, "R2", 350, 116, 390, 128, 10);
    add_text_line(builder, page, "R3", 350, 132, 390, 144, 10);

    page = qw_builder_add_fixed_page(builder, 600.0, 800.0, 0);
    add_text_line(builder, page, "P1", 60, 100, 120, 112, 11);
    add_text_line(builder, page, "P2", 60, 114, 120, 126, 11);
    add_text_line(builder, page, "P3", 60, 240, 120, 252, 11);

    return qw_document_builder_finish(builder, &error);
}

static size_t block_text(const QwBlock *block, char *out, size_t capacity) {
    size_t used = 0;
    size_t i;
    for (i = 0; i < block->run_count && used + 1 < capacity; i++) {
        const char *text = block->runs[i].text != NULL ? block->runs[i].text : "";
        size_t length = strlen(text);
        if (used + length + 1 >= capacity) {
            length = capacity - used - 1;
        }
        memcpy(out + used, text, length);
        used += length;
    }
    out[used] = '\0';
    return used;
}

static void check_layout(void) {
    QwDocument *fixed = build_fixed_document();
    QwError error;
    QwDocumentBuilder *builder;
    QwDocument *flow;
    QwLayoutOptions options;
    QwLayoutStats stats;
    QwReport *report = qw_report_create();
    const QwFlowView *view;
    size_t count = 0;
    size_t links = 0;

    CHECK(fixed != NULL);
    CHECK(report != NULL);
    if (fixed == NULL || report == NULL) {
        qw_document_free(fixed);
        qw_report_destroy(report);
        return;
    }
    CHECK(qw_document_fixed(fixed) != NULL);
    CHECK(qw_document_flow(fixed) == NULL);

    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    CHECK(builder != NULL);
    qw_layout_options_init(&options);
    CHECK(qw_layout_fixed_to_flow(fixed, builder, &options, &stats, report) ==
          QW_STATUS_OK);
    flow = qw_document_builder_finish(builder, &error);
    CHECK(flow != NULL);
    if (flow == NULL) {
        qw_document_free(fixed);
        qw_report_destroy(report);
        return;
    }
    CHECK(stats.pages == 2);
    CHECK(stats.lines == 9);
    CHECK(stats.blocks == 4);
    CHECK(stats.columns == 2);
    CHECK(stats.has_confidence == 1);

    view = qw_document_flow(flow);
    CHECK(view != NULL);
    if (view != NULL) {
        const QwSection *section = &view->sections[0];
        char text[128];
        CHECK(section->block_count == 5); /* 2 + page break + 2 */
        CHECK(section->blocks[0].kind == QW_BLOCK_PARAGRAPH);
        CHECK(section->blocks[1].kind == QW_BLOCK_PARAGRAPH);
        CHECK(section->blocks[2].kind == QW_BLOCK_PAGE_BREAK);
        CHECK(section->blocks[3].kind == QW_BLOCK_PARAGRAPH);
        CHECK(section->blocks[4].kind == QW_BLOCK_PARAGRAPH);
        block_text(&section->blocks[0], text, sizeof(text));
        CHECK(strcmp(text, "L1 L2 L3") == 0);
        block_text(&section->blocks[1], text, sizeof(text));
        CHECK(strcmp(text, "R1 R2 R3") == 0);
        block_text(&section->blocks[3], text, sizeof(text));
        CHECK(strcmp(text, "P1 P2") == 0);
        block_text(&section->blocks[4], text, sizeof(text));
        CHECK(strcmp(text, "P3") == 0);
        CHECK(section->blocks[0].has_bbox == 1);
        CHECK(section->blocks[0].confidence > 0.0);
        CHECK(section->blocks[0].run_count == 5); /* 3 runs + 2 separators */
        CHECK(strcmp(section->blocks[0].runs[0].style.font_name, "Test Font") ==
              0);
        CHECK(section->blocks[0].runs[0].style.font_size == 10);
    }
    CHECK(qw_document_links(flow, &links) != NULL && links == 4);
    CHECK(qw_report_warning_count(report) == 0);
    qw_document_free(flow);
    qw_document_free(fixed);
    qw_report_destroy(report);
    (void)count;
}

static void check_determinism(void) {
    QwDocument *fixed = build_fixed_document();
    QwDocument *first = NULL;
    QwDocument *second = NULL;
    QwBuffer first_json;
    QwBuffer second_json;
    QwError error;
    QwLayoutOptions options;

    CHECK(fixed != NULL);
    if (fixed == NULL) {
        return;
    }
    qw_error_clear(&error);
    qw_layout_options_init(&options);
    {
        QwDocumentBuilder *builder = qw_document_builder_create(&error);
        CHECK(builder != NULL);
        CHECK(qw_layout_fixed_to_flow(fixed, builder, &options, NULL, NULL) ==
              QW_STATUS_OK);
        first = qw_document_builder_finish(builder, &error);
    }
    {
        QwDocumentBuilder *builder = qw_document_builder_create(&error);
        CHECK(builder != NULL);
        CHECK(qw_layout_fixed_to_flow(fixed, builder, &options, NULL, NULL) ==
              QW_STATUS_OK);
        second = qw_document_builder_finish(builder, &error);
    }
    CHECK(first != NULL && second != NULL);
    if (first != NULL && second != NULL) {
        qw_buffer_init(&first_json);
        qw_buffer_init(&second_json);
        CHECK(qw_document_serialize(first, QW_IR_FORMAT_JSON, &first_json) ==
              QW_STATUS_OK);
        CHECK(qw_document_serialize(second, QW_IR_FORMAT_JSON, &second_json) ==
              QW_STATUS_OK);
        CHECK(first_json.size == second_json.size);
        CHECK(first_json.size > 0 &&
              memcmp(first_json.data, second_json.data, first_json.size) == 0);
        qw_buffer_free(&first_json);
        qw_buffer_free(&second_json);
    }
    qw_document_free(first);
    qw_document_free(second);
    qw_document_free(fixed);
}

static void check_unsupported(void) {
    QwError error;
    QwDocumentBuilder *builder = qw_document_builder_create(&error);
    QwDocument *flow_only;
    QwSection *section;
    QwDocumentBuilder *target;

    CHECK(builder != NULL);
    if (builder == NULL) {
        return;
    }
    section = qw_builder_add_flow_section(builder);
    qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH);
    flow_only = qw_document_builder_finish(builder, &error);
    CHECK(flow_only != NULL);
    if (flow_only == NULL) {
        return;
    }
    builder = qw_document_builder_create(&error);
    CHECK(builder != NULL);
    target = builder;
    CHECK(qw_layout_fixed_to_flow(flow_only, target, NULL, NULL, NULL) ==
          QW_STATUS_ERR_UNSUPPORTED);
    qw_document_builder_destroy(target);
    qw_document_free(flow_only);
}

static void check_structures(void) {
    QwError error;
    QwDocumentBuilder *builder = qw_document_builder_create(&error);
    QwFixedPage *page;
    QwFixedBlock *table_block;
    QwFixedBlock *image_block;
    QwArena *arena;
    QwDocument *fixed;
    QwDocumentBuilder *target;
    QwDocument *flow;
    const QwFlowView *view;

    CHECK(builder != NULL);
    if (builder == NULL) {
        return;
    }
    arena = qw_document_builder_arena(builder);
    page = qw_builder_add_fixed_page(builder, 600.0, 800.0, 0);
    add_text_line(builder, page, "Body", 50, 50, 120, 64, 12);

    table_block = qw_fixed_page_add_block(page, QW_FIXED_TABLE);
    CHECK(table_block != NULL);
    if (table_block != NULL) {
        size_t i;
        table_block->bbox.x0 = 50;
        table_block->bbox.y0 = 100;
        table_block->bbox.x1 = 250;
        table_block->bbox.y1 = 160;
        table_block->table.row_count = 2;
        table_block->table.column_count = 2;
        table_block->table.has_header = 1;
        table_block->table.cell_count = 4;
        table_block->table.cells = (QwCell *)qw_arena_zalloc(
            arena, 4u * sizeof(QwCell), sizeof(void *));
        CHECK(table_block->table.cells != NULL);
        if (table_block->table.cells != NULL) {
            for (i = 0; i < 4; i++) {
                table_block->table.cells[i].row = i / 2u;
                table_block->table.cells[i].column = i % 2u;
                table_block->table.cells[i].row_span = 1;
                table_block->table.cells[i].column_span = 1;
                table_block->table.cells[i].is_header = i < 2u;
            }
            table_block->table.cells[0].text = qw_arena_strdup(arena, "A");
            table_block->table.cells[1].text = qw_arena_strdup(arena, "B");
            table_block->table.cells[2].text = qw_arena_strdup(arena, "C");
            table_block->table.cells[3].text = qw_arena_strdup(arena, "D");
        }
        table_block->has_table = 1;
    }

    image_block = qw_fixed_page_add_block(page, QW_FIXED_IMAGE);
    CHECK(image_block != NULL);
    if (image_block != NULL) {
        image_block->bbox.x0 = 300;
        image_block->bbox.y0 = 100;
        image_block->bbox.x1 = 400;
        image_block->bbox.y1 = 200;
        image_block->image.href = qw_arena_strdup(arena, "media/pic.png");
        image_block->image.name = qw_arena_strdup(arena, "pic.png");
        image_block->image.media_type = qw_arena_strdup(arena, "image/png");
    }

    fixed = qw_document_builder_finish(builder, &error);
    CHECK(fixed != NULL);
    if (fixed == NULL) {
        return;
    }
    target = qw_document_builder_create(&error);
    CHECK(target != NULL);
    if (target == NULL) {
        qw_document_free(fixed);
        return;
    }
    CHECK(qw_layout_fixed_to_flow(fixed, target, NULL, NULL, NULL) ==
          QW_STATUS_OK);
    flow = qw_document_builder_finish(target, &error);
    CHECK(flow != NULL);
    if (flow != NULL) {
        size_t i;
        int saw_table = 0;
        int saw_image = 0;
        view = qw_document_flow(flow);
        CHECK(view != NULL && view->section_count == 1);
        if (view != NULL && view->section_count == 1) {
            const QwSection *section = &view->sections[0];
            for (i = 0; i < section->block_count; i++) {
                const QwBlock *block = &section->blocks[i];
                if (block->kind == QW_BLOCK_TABLE) {
                    saw_table = 1;
                    CHECK(block->table.row_count == 2);
                    CHECK(block->table.column_count == 2);
                    CHECK(block->table.has_header == 1);
                    CHECK(block->table.cells != NULL &&
                          block->table.cells[0].text != NULL &&
                          strcmp(block->table.cells[0].text, "A") == 0);
                    CHECK(block->table.cells != NULL &&
                          block->table.cells[3].text != NULL &&
                          strcmp(block->table.cells[3].text, "D") == 0);
                } else if (block->kind == QW_BLOCK_FIGURE) {
                    saw_image = 1;
                    CHECK(block->figure.image.href != NULL &&
                          strcmp(block->figure.image.href, "media/pic.png") == 0);
                }
            }
        }
        CHECK(saw_table);
        CHECK(saw_image);
        qw_document_free(flow);
    }
    qw_document_free(fixed);
}

int main(void) {
    check_layout();
    check_determinism();
    check_unsupported();
    check_structures();
    if (g_failures != 0) {
        fprintf(stderr, "%d layout check(s) failed\n", g_failures);
        return 1;
    }
    printf("quirewise_layout: all checks passed\n");
    return 0;
}
