/* IR v1 JSON round-trip tests. */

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

static QwDocument *build_document(void) {
    QwError error;
    QwDocumentBuilder *builder;
    QwArena *arena;
    QwSection *section;
    QwBlock *block;
    QwRun *run;
    QwFixedPage *page;
    QwFixedBlock *fixed;
    QwFixedTextRun *fixed_run;
    QwSlide *slide;
    QwShape *shape;
    QwWorksheet *worksheet;
    QwSheetCell *cell;
    QwMetadata *metadata;
    QwLink link;
    QwImage image;
    size_t order[1] = {0};

    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    if (builder == NULL) {
        return NULL;
    }
    arena = qw_document_builder_arena(builder);
    qw_document_builder_set_fingerprint(builder, "sha256:source", "sha256:opts");
    qw_document_builder_set_source(builder, "docx", 12345, "a/b.docx");
    metadata = qw_document_builder_metadata(builder);
    metadata->title = qw_arena_strdup(arena, "标题 \"quoted\"");
    metadata->author = qw_arena_strdup(arena, "Author");
    metadata->language = qw_arena_strdup(arena, "zh");
    qw_document_builder_set_provenance(builder, "docx", "1", "sha256:opts",
                                       0.75, 1);
    qw_document_builder_add_provenance_range(builder, 0, 128);
    qw_document_builder_add_provenance_range(builder, 512, 64);

    section = qw_builder_add_flow_section(builder);
    block = qw_flow_section_add_block(section, QW_BLOCK_HEADING);
    block->heading_level = 2;
    run = qw_block_add_run(block);
    run->text = qw_arena_strdup(arena, "Head");
    run->style.font_family = qw_arena_strdup(arena, "Serif");
    run->style.font_size = 18.5;
    run->style.flags = QW_STYLE_BOLD | QW_STYLE_ITALIC;
    run->style.color = 0xFF102030u;

    block = qw_flow_section_add_block(section, QW_BLOCK_LIST);
    block->list.kind = QW_LIST_ORDERED;
    block->list.level = 2;
    block->list.ordinal = 3;
    run = qw_block_add_run(block);
    run->text = qw_arena_strdup(arena, "item");
    run->href = qw_arena_strdup(arena, "https://example.invalid/x");

    block = qw_flow_section_add_block(section, QW_BLOCK_TABLE);
    qw_block_init_table(block, 2, 2, 1);
    qw_table_cell(block, 0, 0)->text = qw_arena_strdup(arena, "h1");
    qw_table_cell(block, 0, 1)->text = qw_arena_strdup(arena, "h2");
    qw_table_cell(block, 1, 0)->text = qw_arena_strdup(arena, "c1");
    qw_table_cell(block, 1, 0)->row_span = 1;
    qw_table_cell(block, 1, 1)->text = qw_arena_strdup(arena, "c2");

    block = qw_flow_section_add_block(section, QW_BLOCK_FIGURE);
    memset(&image, 0, sizeof(image));
    image.media_type = "image/png";
    image.name = "media/image1.png";
    image.data = (const uint8_t *)"\x89PNG\r\n\x1a\n";
    image.size = 8;
    image.pixel_width = 2;
    image.pixel_height = 3;
    image.alt = "alt text";
    qw_block_set_figure(block, &image, "Figure caption");

    block = qw_flow_section_add_block(section, QW_BLOCK_CODE);
    block->language = qw_arena_strdup(arena, "c");
    run = qw_block_add_run(block);
    run->text = qw_arena_strdup(arena, "int main(void);");

    block = qw_flow_section_add_block(section, QW_BLOCK_HR);
    block = qw_flow_section_add_block(section, QW_BLOCK_FOOTNOTE);
    run = qw_block_add_run(block);
    run->text = qw_arena_strdup(arena, "footnote");

    page = qw_builder_add_fixed_page(builder, 612.0, 792.0, 0);
    fixed = qw_fixed_page_add_block(page, QW_FIXED_TEXT);
    fixed->bbox.x0 = 1.5;
    fixed->bbox.y0 = 2.25;
    fixed->bbox.x1 = 30.125;
    fixed->bbox.y1 = 40.0;
    fixed_run = qw_fixed_block_add_text_run(fixed);
    fixed_run->text = qw_arena_strdup(arena, "fixed text");
    fixed_run->bbox = fixed->bbox;
    fixed_run->font_name = qw_arena_strdup(arena, "Helvetica");
    fixed_run->font_size = 11.0;
    fixed_run->has_transform = 1;
    fixed_run->transform.a = 1;
    fixed_run->transform.b = 0;
    fixed_run->transform.c = 0;
    fixed_run->transform.d = 1;
    fixed_run->transform.e = 5.5;
    fixed_run->transform.f = -7.25;
    qw_fixed_page_set_reading_order(page, order, 1, 0.9, 1);

    slide = qw_builder_add_slide(builder, 800.0, 600.0);
    slide->notes = qw_arena_strdup(arena, "speaker notes");
    shape = qw_slide_add_shape(slide, QW_SHAPE_TEXT);
    shape->has_bbox = 1;
    shape->bbox.x0 = 0;
    shape->bbox.y0 = 0;
    shape->bbox.x1 = 10;
    shape->bbox.y1 = 10;
    shape->z_order = 1;
    run = qw_shape_add_run(shape);
    run->text = qw_arena_strdup(arena, "slide text");

    worksheet = qw_builder_add_worksheet(builder, "Data");
    cell = qw_worksheet_add_cell(worksheet, 0, 0);
    cell->kind = QW_SHEET_VALUE_TEXT;
    cell->text = qw_arena_strdup(arena, "name");
    cell->style.bold = 1;
    cell = qw_worksheet_add_cell(worksheet, 0, 1);
    cell->kind = QW_SHEET_VALUE_NUMBER;
    cell->number = 42.25;
    cell->formula = qw_arena_strdup(arena, "=SUM(A1:A2)");
    cell = qw_worksheet_add_cell(worksheet, 1, 0);
    cell->kind = QW_SHEET_VALUE_BOOLEAN;
    cell->boolean = 1;
    {
        QwCellRange range;
        range.first_row = 0;
        range.last_row = 0;
        range.first_column = 0;
        range.last_column = 1;
        qw_worksheet_add_merge(worksheet, range);
    }

    memset(&link, 0, sizeof(link));
    link.kind = QW_LINK_FLOW_TO_FIXED;
    link.flow_block_id = "flow:block:0";
    link.fixed_page = 0;
    link.has_fixed_page = 1;
    link.has_bbox = 1;
    link.bbox.x0 = 1;
    link.bbox.y0 = 2;
    link.bbox.x1 = 3;
    link.bbox.y1 = 4;
    qw_document_builder_add_link(builder, &link);
    memset(&link, 0, sizeof(link));
    link.kind = QW_LINK_FLOW_TABLE_TO_SHEET;
    link.flow_block_id = "flow:block:2";
    link.sheet_name = "Data";
    link.range.first_row = 0;
    link.range.last_row = 3;
    link.range.first_column = 1;
    link.range.last_column = 2;
    qw_document_builder_add_link(builder, &link);
    qw_document_builder_add_warning(builder, "test/warn", "message", "page 1");
    qw_document_builder_add_loss(builder, QW_FEATURE_LAYOUT, QW_LOSS_STRUCTURAL,
                                 "layout dropped");

    return qw_document_builder_finish(builder, &error);
}

static void check_flow(const QwDocument *document) {
    const QwFlowView *flow = qw_document_flow(document);
    const QwSection *section;
    const QwBlock *block;

    CHECK(flow != NULL);
    if (flow == NULL) {
        return;
    }
    CHECK(flow->section_count == 1);
    section = &flow->sections[0];
    CHECK(section->block_count == 7);
    block = &section->blocks[0];
    CHECK(block->kind == QW_BLOCK_HEADING);
    CHECK(block->heading_level == 2);
    CHECK(block->run_count == 1);
    CHECK(strcmp(block->runs[0].text, "Head") == 0);
    CHECK(strcmp(block->runs[0].style.font_family, "Serif") == 0);
    CHECK(block->runs[0].style.font_size == 18.5);
    CHECK(block->runs[0].style.flags == (QW_STYLE_BOLD | QW_STYLE_ITALIC));
    CHECK(block->runs[0].style.color == 0xFF102030u);

    block = &section->blocks[1];
    CHECK(block->kind == QW_BLOCK_LIST);
    CHECK(block->list.kind == QW_LIST_ORDERED);
    CHECK(block->list.level == 2);
    CHECK(block->list.ordinal == 3);
    CHECK(strcmp(block->runs[0].href, "https://example.invalid/x") == 0);

    block = &section->blocks[2];
    CHECK(block->kind == QW_BLOCK_TABLE);
    CHECK(block->table.row_count == 2);
    CHECK(block->table.column_count == 2);
    CHECK(block->table.has_header == 1);
    CHECK(block->table.cell_count == 4);
    CHECK(strcmp(block->table.cells[3].text, "c2") == 0);

    block = &section->blocks[3];
    CHECK(block->kind == QW_BLOCK_FIGURE);
    CHECK(block->figure.image.size == 8);
    CHECK(block->figure.image.data != NULL &&
          memcmp(block->figure.image.data, "\x89PNG\r\n\x1a\n", 8) == 0);
    CHECK(block->figure.image.pixel_width == 2);
    CHECK(strcmp(block->figure.image.alt, "alt text") == 0);
    CHECK(strcmp(block->figure.caption, "Figure caption") == 0);

    block = &section->blocks[4];
    CHECK(block->kind == QW_BLOCK_CODE);
    CHECK(strcmp(block->language, "c") == 0);
    CHECK(section->blocks[5].kind == QW_BLOCK_HR);
    CHECK(section->blocks[6].kind == QW_BLOCK_FOOTNOTE);
    CHECK(strcmp(section->blocks[6].runs[0].text, "footnote") == 0);
}

static void check_views(const QwDocument *document) {
    const QwFixedView *fixed = qw_document_fixed(document);
    const QwPresentationView *presentation = qw_document_presentation(document);
    const QwSheetView *sheet = qw_document_sheet(document);

    CHECK(fixed != NULL && fixed->page_count == 1);
    if (fixed != NULL && fixed->page_count == 1) {
        const QwFixedPage *page = &fixed->pages[0];
        CHECK(page->width == 612.0);
        CHECK(page->height == 792.0);
        CHECK(page->block_count == 1);
        CHECK(page->blocks[0].kind == QW_FIXED_TEXT);
        CHECK(page->blocks[0].bbox.x0 == 1.5);
        CHECK(page->blocks[0].bbox.y1 == 40.0);
        CHECK(page->blocks[0].text_run_count == 1);
        CHECK(strcmp(page->blocks[0].text_runs[0].text, "fixed text") == 0);
        CHECK(strcmp(page->blocks[0].text_runs[0].font_name, "Helvetica") == 0);
        CHECK(page->blocks[0].text_runs[0].has_transform == 1);
        CHECK(page->blocks[0].text_runs[0].transform.e == 5.5);
        CHECK(page->blocks[0].text_runs[0].transform.f == -7.25);
        CHECK(page->reading_order_count == 1);
        CHECK(page->reading_order[0] == 0);
        CHECK(page->has_reading_order_confidence == 1);
        CHECK(page->reading_order_confidence == 0.9);
    }

    CHECK(presentation != NULL && presentation->slide_count == 1);
    if (presentation != NULL && presentation->slide_count == 1) {
        const QwSlide *slide = &presentation->slides[0];
        CHECK(slide->width == 800.0);
        CHECK(strcmp(slide->notes, "speaker notes") == 0);
        CHECK(slide->shape_count == 1);
        CHECK(slide->shapes[0].kind == QW_SHAPE_TEXT);
        CHECK(slide->shapes[0].z_order == 1);
        CHECK(strcmp(slide->shapes[0].runs[0].text, "slide text") == 0);
    }

    CHECK(sheet != NULL && sheet->worksheet_count == 1);
    if (sheet != NULL && sheet->worksheet_count == 1) {
        const QwWorksheet *worksheet = &sheet->worksheets[0];
        CHECK(strcmp(worksheet->name, "Data") == 0);
        CHECK(worksheet->cell_count == 3);
        CHECK(worksheet->cells[0].kind == QW_SHEET_VALUE_TEXT);
        CHECK(strcmp(worksheet->cells[0].text, "name") == 0);
        CHECK(worksheet->cells[0].style.bold == 1);
        CHECK(worksheet->cells[1].kind == QW_SHEET_VALUE_NUMBER);
        CHECK(worksheet->cells[1].number == 42.25);
        CHECK(strcmp(worksheet->cells[1].formula, "=SUM(A1:A2)") == 0);
        CHECK(worksheet->cells[2].kind == QW_SHEET_VALUE_BOOLEAN);
        CHECK(worksheet->cells[2].boolean == 1);
        CHECK(worksheet->merge_count == 1);
        CHECK(worksheet->merges[0].last_column == 1);
    }

    CHECK(strcmp(qw_document_metadata(document)->title, "标题 \"quoted\"") == 0);
    CHECK(qw_document_metadata(document)->has_page_count == 1);
    CHECK(qw_document_metadata(document)->page_count == 1);
    CHECK(strcmp(qw_document_provenance(document)->reader_id, "docx") == 0);
    CHECK(qw_document_provenance(document)->range_count == 2);
    CHECK(qw_document_provenance(document)->ranges[1].offset == 512);
    {
        size_t count = 0;
        const QwLink *links = qw_document_links(document, &count);
        CHECK(links != NULL && count == 2);
        CHECK(links != NULL && links[0].kind == QW_LINK_FLOW_TO_FIXED);
        CHECK(links != NULL && strcmp(links[0].flow_block_id, "flow:block:0") == 0);
        CHECK(links != NULL && links[1].kind == QW_LINK_FLOW_TABLE_TO_SHEET);
        CHECK(links != NULL && links[1].range.last_row == 3);
        CHECK(links != NULL && links[1].range.first_column == 1);
        CHECK(links != NULL && links[1].range.last_column == 2);
        CHECK(qw_document_warnings(document, &count) != NULL && count == 1);
        CHECK(qw_document_losses(document, &count) != NULL && count == 1);
    }
}

static void check_round_trip(void) {
    QwDocument *original = build_document();
    QwDocument *parsed = NULL;
    QwBuffer first;
    QwBuffer second;
    QwError error;

    CHECK(original != NULL);
    if (original == NULL) {
        return;
    }
    qw_error_clear(&error);
    qw_buffer_init(&first);
    qw_buffer_init(&second);
    CHECK(qw_document_serialize(original, QW_IR_FORMAT_JSON, &first) ==
          QW_STATUS_OK);
    CHECK(first.size > 0);
    CHECK(strstr((const char *)first.data, "\"schema_version\": \"1.0\"") != NULL);
    CHECK(strstr((const char *)first.data, "\"data_base64\"") != NULL);

    CHECK(qw_document_parse(first.data, first.size, &parsed, &error) ==
          QW_STATUS_OK);
    if (parsed != NULL) {
        check_flow(parsed);
        check_views(parsed);
        CHECK(strcmp(qw_document_id(parsed), qw_document_id(original)) == 0);
        CHECK(qw_document_serialize(parsed, QW_IR_FORMAT_JSON, &second) ==
              QW_STATUS_OK);
        CHECK(first.size == second.size);
        if (first.size == second.size) {
            CHECK(memcmp(first.data, second.data, first.size) == 0);
        }
        qw_document_free(parsed);
    }
    qw_document_free(original);
    qw_buffer_free(&first);
    qw_buffer_free(&second);
}

static void check_malformed(void) {
    QwDocument *document = NULL;
    QwError error;
    const char *bad = "{\"schema_version\": \"1.0\", \"views\": ";
    qw_error_clear(&error);
    CHECK(qw_document_parse(bad, strlen(bad), &document, &error) != QW_STATUS_OK);
    CHECK(document == NULL);
    CHECK(qw_error_is_set(&error));
}

int main(void) {
    check_round_trip();
    check_malformed();
    if (g_failures != 0) {
        fprintf(stderr, "%d json check(s) failed\n", g_failures);
        return 1;
    }
    printf("quirewise_core_json: all checks passed\n");
    return 0;
}
