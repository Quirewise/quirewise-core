/* Contract tests for Quirewise::Core (IR, I/O, registry, verbs). */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/core.h"

static int g_failures;

#define CHECK(condition)                                                       \
    do {                                                                       \
        if (!(condition)) {                                                    \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
            g_failures++;                                                      \
        }                                                                      \
    } while (0)

#define CHECK_OK(expression) CHECK((expression) == QW_STATUS_OK)

/* ---------------------------------------------------------- fake provider -- */

static int fake_read(const QwProvider *provider, QwSource *source,
                     const QwReadOptions *options, QwDocumentBuilder *builder,
                     QwReport *report) {
    QwArena *arena = qw_document_builder_arena(builder);
    QwBuffer buffer;
    QwError error;
    QwLimits limits;
    QwSection *section;
    size_t start = 0;
    size_t i;
    char *text;
    size_t text_size = 0;
    int status;

    (void)provider;
    (void)options;
    qw_buffer_init(&buffer);
    qw_limits_init(&limits);
    status = qw_source_read_all(source, &buffer, &limits, &error);
    if (status != QW_STATUS_OK) {
        qw_report_set_error(report, &error);
        qw_buffer_free(&buffer);
        return status;
    }
    text = qw_arena_strndup(arena, (const char *)buffer.data, buffer.size);
    text_size = buffer.size;
    if (text == NULL) {
        qw_buffer_free(&buffer);
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    section = qw_builder_add_flow_section(builder);
    if (section == NULL) {
        qw_buffer_free(&buffer);
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    for (i = 0; i <= text_size; i++) {
        if (i == text_size || text[i] == '\n') {
            size_t length = i - start;
            if (length > 0 && text[start + length - 1] == '\r') {
                length--;
            }
            if (length > 0) {
                QwBlock *block =
                    qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH);
                QwRun *run;
                if (block == NULL) {
                    qw_buffer_free(&buffer);
                    return QW_STATUS_ERR_OUT_OF_MEMORY;
                }
                run = qw_block_add_run(block);
                if (run == NULL) {
                    qw_buffer_free(&buffer);
                    return QW_STATUS_ERR_OUT_OF_MEMORY;
                }
                run->text = qw_arena_strndup(arena, text + start, length);
            }
            start = i + 1;
        }
    }
    qw_buffer_free(&buffer);
    return QW_STATUS_OK;
}

static int fake_write(const QwProvider *provider, const QwDocument *document,
                      const QwWriteOptions *options, QwSink *sink,
                      QwReport *report) {
    const QwFlowView *flow = qw_document_flow(document);
    int first = 1;
    int status = QW_STATUS_OK;
    size_t i;
    size_t j;

    (void)provider;
    (void)options;
    (void)report;
    if (flow == NULL) {
        return QW_STATUS_ERR_UNSUPPORTED;
    }
    for (i = 0; i < flow->section_count && status == QW_STATUS_OK; i++) {
        const QwSection *section = &flow->sections[i];
        for (j = 0; j < section->block_count && status == QW_STATUS_OK; j++) {
            const QwBlock *block = &section->blocks[j];
            size_t k;
            if (!first) {
                status = qw_sink_write_all(sink, "\n", 1);
            }
            first = 0;
            for (k = 0; k < block->run_count && status == QW_STATUS_OK; k++) {
                const char *text = block->runs[k].text != NULL
                                       ? block->runs[k].text
                                       : "";
                status = qw_sink_write_all(sink, text, strlen(text));
            }
        }
    }
    return status;
}

static const char *const fake_formats[] = {"txt"};
static const char *const fake_targets[] = {"txt"};
static const QwExtension fake_extensions[] = {{".txt", "txt"}};
static const QwMagic fake_magic[] = {{(const uint8_t *)"TXT1", 4, 0, "txt", 90}};

static const QwProvider fake_provider = {
    "txt",
    "1",
    fake_formats,
    1,
    fake_extensions,
    1,
    {QW_VIEW_MASK(QW_VIEW_FLOW), QW_TIER_T2, QW_QUALITY_B,
     QW_REPAIR_MASK_R1 | QW_REPAIR_MASK_R2, fake_read},
    {fake_targets, 1, QW_VIEW_MASK(QW_VIEW_FLOW), QW_VIEW_MASK(QW_VIEW_FLOW),
     QW_FEATURE_TEXT | QW_FEATURE_LAYOUT, QW_TIER_T2, QW_QUALITY_B, fake_write},
    {0, 0, 0, 0, 0, 0},
{"corpus/quirewise-txt/txt@1.0", NULL, 0, "reports/quirewise-txt/txt.json"},
    fake_magic,
    1};

static int fake_cancel(void *context) {
    return context != NULL && *(int *)context != 0;
}

/* ------------------------------------------------------------- helpers ---- */

static void check_arena_and_buffer(void) {
    QwArena *arena = qw_arena_create(256);
    QwBuffer buffer;
    char *text;
    void *block;

    CHECK(arena != NULL);
    text = qw_arena_strdup(arena, "quirewise");
    CHECK(text != NULL);
    CHECK(strcmp(text, "quirewise") == 0);
    text = qw_arena_printf(arena, "%s:%d", "v", 4);
    CHECK(strcmp(text, "v:4") == 0);
    block = qw_arena_alloc(arena, 1024, 8);
    CHECK(block != NULL);
    CHECK(((uintptr_t)block % 8u) == 0);
    CHECK(qw_arena_bytes(arena) >= 1024);
    qw_arena_destroy(arena);

    qw_buffer_init(&buffer);
    CHECK_OK(qw_buffer_append_cstr(&buffer, "abc"));
    CHECK_OK(qw_buffer_append(&buffer, "de", 2));
    CHECK(buffer.size == 5);
    CHECK(memcmp(buffer.data, "abcde", 5) == 0);
    CHECK_OK(qw_buffer_terminate(&buffer));
    CHECK(strcmp((const char *)buffer.data, "abcde") == 0);
    qw_buffer_free(&buffer);
}

static void check_errors(void) {
    QwError error;
    qw_error_clear(&error);
    CHECK(!qw_error_is_set(&error));
    qw_error_set(&error, QW_STATUS_ERR_FORMAT, "pdf/xref_corrupt",
                 "cross reference table is damaged");
    CHECK(qw_error_is_set(&error));
    CHECK(error.category == QW_CATEGORY_FORMAT);
    CHECK(strcmp(error.code, "pdf/xref_corrupt") == 0);
    CHECK(strcmp(qw_status_name(error.status), "FORMAT") == 0);
    CHECK(strcmp(qw_category_name(error.category), "format") == 0);
    qw_error_set_location(&error, "page 3");
    CHECK(strcmp(error.location, "page 3") == 0);
    qw_error_set_flags(&error, 1, 1);
    CHECK(error.recoverable == 1 && error.partial == 1);
    CHECK(qw_status_category(QW_STATUS_ERR_RESOURCE_LIMIT) ==
          QW_CATEGORY_RESOURCE);
    CHECK(qw_status_category(QW_STATUS_ERR_SECURITY) == QW_CATEGORY_SECURITY);
}

static void check_io(void) {
    QwSource source;
    QwBuffer buffer;
    QwError error;
    QwLimits limits;
    size_t got = 0;
    uint64_t offset = 0;
    uint64_t size = 0;
    char chunk[8];

    qw_error_clear(&error);
    CHECK_OK(qw_source_memory("hello world", 11, &source));
    CHECK(qw_source_seekable(&source) == 1);
    CHECK_OK(source.size(source.ctx, &size));
    CHECK(size == 11);
    qw_buffer_init(&buffer);
    CHECK_OK(qw_source_read_prefix(&source, 5, &buffer, &error));
    CHECK(buffer.size == 5);
    CHECK(memcmp(buffer.data, "hello", 5) == 0);
    qw_buffer_free(&buffer);
    CHECK_OK(source.tell(source.ctx, &offset));
    CHECK(offset == 5);
    CHECK_OK(source.seek(source.ctx, 6));
    CHECK_OK(source.read(source.ctx, chunk, sizeof(chunk), &got));
    CHECK(got == 5);
    CHECK(memcmp(chunk, "world", 5) == 0);
    CHECK_OK(source.read(source.ctx, chunk, sizeof(chunk), &got));
    CHECK(got == 0);
    qw_source_close(&source);
    CHECK(source.read == NULL);

    /* Slice. */
    CHECK_OK(qw_source_memory_slice("0123456789", 10, 2, 4, &source));
    qw_buffer_init(&buffer);
    qw_limits_init(&limits);
    CHECK_OK(qw_source_read_all(&source, &buffer, &limits, &error));
    CHECK(buffer.size == 4);
    CHECK(memcmp(buffer.data, "2345", 4) == 0);
    qw_buffer_free(&buffer);
    qw_source_close(&source);

    /* Byte budget. */
    limits.max_bytes = 3;
    CHECK_OK(qw_source_memory("abcdef", 6, &source));
    qw_buffer_init(&buffer);
    CHECK(qw_source_read_all(&source, &buffer, &limits, &error) ==
          QW_STATUS_ERR_RESOURCE_LIMIT);
    CHECK(error.category == QW_CATEGORY_RESOURCE);
    qw_buffer_free(&buffer);
    qw_source_close(&source);

    /* File source and atomic file sink. */
    qw_limits_init(&limits);
    remove("core_test_io.bin");
    {
        QwSink sink;
        QwSource reader;
        CHECK_OK(qw_sink_file("core_test_io.bin", 0, &sink, &error));
        CHECK_OK(qw_sink_write_all(&sink, "atomic", 6));
        CHECK_OK(qw_sink_close(&sink));
        CHECK_OK(qw_source_file("core_test_io.bin", &reader, &error));
        qw_buffer_init(&buffer);
        CHECK_OK(qw_source_read_all(&reader, &buffer, &limits, &error));
        CHECK(buffer.size == 6);
        CHECK(buffer.data != NULL && memcmp(buffer.data, "atomic", 6) == 0);
        qw_buffer_free(&buffer);
        qw_source_close(&reader);

        /* Refusing to overwrite. */
        CHECK(qw_sink_file("core_test_io.bin", 0, &sink, &error) ==
              QW_STATUS_ERR_IO);
        CHECK(strcmp(error.code, "io/exists") == 0);

        /* Explicit overwrite. */
        CHECK_OK(qw_sink_file("core_test_io.bin", 1, &sink, &error));
        CHECK_OK(qw_sink_write_all(&sink, "second", 6));
        CHECK_OK(qw_sink_close(&sink));
        CHECK_OK(qw_source_file("core_test_io.bin", &reader, &error));
        qw_buffer_init(&buffer);
        CHECK_OK(qw_source_read_all(&reader, &buffer, &limits, &error));
        CHECK(buffer.size == 6);
        CHECK(buffer.data != NULL && memcmp(buffer.data, "second", 6) == 0);
        qw_buffer_free(&buffer);
        qw_source_close(&reader);
    }
    remove("core_test_io.bin");
}

static QwDocument *build_rich_document(void) {
    QwError error;
    QwDocumentBuilder *builder;
    QwDocument *document;
    QwSection *section;
    QwBlock *block;
    QwRun *run;
    QwFixedPage *page;
    QwFixedBlock *fixed;
    QwFixedTextRun *text_run;
    QwSlide *slide;
    QwShape *shape;
    QwWorksheet *worksheet;
    QwSheetCell *cell;
    QwMetadata *metadata;
    QwLink link;
    QwImage image;

    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    CHECK(builder != NULL);
    if (builder == NULL) {
        return NULL;
    }
    qw_document_builder_set_fingerprint(builder, "sha256:source",
                                        "sha256:options");
    CHECK_OK(qw_document_builder_set_source(builder, "txt", 42, "input.txt"));
    metadata = qw_document_builder_metadata(builder);
    metadata->title = qw_arena_strdup(qw_document_builder_arena(builder), "Title");
    metadata->language = qw_arena_strdup(qw_document_builder_arena(builder), "zh");

    section = qw_builder_add_flow_section(builder);
    CHECK(section != NULL);
    block = qw_flow_section_add_block(section, QW_BLOCK_HEADING);
    block->heading_level = 1;
    run = qw_block_add_run(block);
    run->text = qw_arena_strdup(qw_document_builder_arena(builder), "Heading");
    run->style.flags = QW_STYLE_BOLD;

    block = qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH);
    run = qw_block_add_run(block);
    run->text = qw_arena_strdup(qw_document_builder_arena(builder), "Body");
    run->href = qw_arena_strdup(qw_document_builder_arena(builder),
                                "https://example.invalid/");

    block = qw_flow_section_add_block(section, QW_BLOCK_TABLE);
    CHECK_OK(qw_block_init_table(block, 2, 2, 1));
    CHECK(qw_table_cell(block, 0, 0) != NULL);
    qw_table_cell(block, 0, 0)->text =
        qw_arena_strdup(qw_document_builder_arena(builder), "a");
    qw_table_cell(block, 0, 1)->text =
        qw_arena_strdup(qw_document_builder_arena(builder), "b");
    qw_table_cell(block, 1, 0)->text =
        qw_arena_strdup(qw_document_builder_arena(builder), "c");
    qw_table_cell(block, 1, 1)->text =
        qw_arena_strdup(qw_document_builder_arena(builder), "d");

    block = qw_flow_section_add_block(section, QW_BLOCK_FIGURE);
    memset(&image, 0, sizeof(image));
    image.media_type = "image/png";
    image.data = (const uint8_t *)"\x89PNG";
    image.size = 4;
    image.pixel_width = 1;
    image.pixel_height = 1;
    CHECK_OK(qw_block_set_figure(block, &image, "Caption"));

    page = qw_builder_add_fixed_page(builder, 612.0, 792.0, 0);
    CHECK(page != NULL);
    fixed = qw_fixed_page_add_block(page, QW_FIXED_TEXT);
    fixed->bbox.x0 = 10;
    fixed->bbox.y0 = 20;
    fixed->bbox.x1 = 100;
    fixed->bbox.y1 = 40;
    text_run = qw_fixed_block_add_text_run(fixed);
    text_run->text = qw_arena_strdup(qw_document_builder_arena(builder), "Fixed");
    text_run->bbox = fixed->bbox;
    {
        size_t order[1] = {0};
        CHECK_OK(qw_fixed_page_set_reading_order(page, order, 1, 0.5, 1));
    }

    slide = qw_builder_add_slide(builder, 960.0, 540.0);
    CHECK(slide != NULL);
    shape = qw_slide_add_shape(slide, QW_SHAPE_TEXT);
    run = qw_shape_add_run(shape);
    run->text = qw_arena_strdup(qw_document_builder_arena(builder), "Slide");

    worksheet = qw_builder_add_worksheet(builder, "Sheet1");
    CHECK(worksheet != NULL);
    cell = qw_worksheet_add_cell(worksheet, 0, 0);
    cell->kind = QW_SHEET_VALUE_NUMBER;
    cell->number = 3.5;
    cell->formula = qw_arena_strdup(qw_document_builder_arena(builder), "=3.5");
    {
        QwCellRange range;
        range.first_row = 0;
        range.last_row = 0;
        range.first_column = 0;
        range.last_column = 1;
        CHECK_OK(qw_worksheet_add_merge(worksheet, range));
    }

    memset(&link, 0, sizeof(link));
    link.kind = QW_LINK_FLOW_TO_FIXED;
    link.flow_block_id = "flow:block:0";
    link.fixed_page = 0;
    link.has_fixed_page = 1;
    CHECK_OK(qw_document_builder_add_link(builder, &link));
    CHECK_OK(qw_document_builder_add_warning(builder, "test/warning", "note",
                                             "flow:block:0"));
    CHECK_OK(qw_document_builder_add_loss(builder, QW_FEATURE_LAYOUT,
                                          QW_LOSS_STRUCTURAL, "test"));

    document = qw_document_builder_finish(builder, &error);
    CHECK(document != NULL);
    return document;
}

static void check_ir(void) {
    QwDocument *document = build_rich_document();
    const QwFlowView *flow;
    const QwFixedView *fixed;
    const QwPresentationView *presentation;
    const QwSheetView *sheet;
    const char *id;
    size_t count = 0;
    QwBlockIter block_iter;
    const QwBlock *block;
    QwPageIter page_iter;
    QwSlideIter slide_iter;
    QwSheetIter sheet_iter;
    QwMetrics metrics;
    size_t blocks = 0;

    CHECK(document != NULL);
    if (document == NULL) {
        return;
    }
    id = qw_document_id(document);
    CHECK(id != NULL && strncmp(id, "sha256:", 7) == 0);
    CHECK(strcmp(qw_document_schema_version(document), "1.0") == 0);
    CHECK(qw_document_view_count(document) == 4);
    CHECK(qw_document_view_kind(document, 0) == QW_VIEW_FLOW);
    CHECK(qw_document_native_view(document) == QW_VIEW_FIXED);

    flow = qw_document_flow(document);
    fixed = qw_document_fixed(document);
    presentation = qw_document_presentation(document);
    sheet = qw_document_sheet(document);
    CHECK(flow != NULL && flow->section_count == 1);
    CHECK(fixed != NULL && fixed->page_count == 1);
    CHECK(presentation != NULL && presentation->slide_count == 1);
    CHECK(sheet != NULL && sheet->worksheet_count == 1);

    CHECK_OK(qw_flow_blocks(document, &block_iter));
    while ((block = qw_flow_block_next(document, &block_iter)) != NULL) {
        blocks++;
        CHECK(strncmp(block->id, "flow:block:", 11) == 0);
    }
    CHECK(blocks == 4);
    CHECK(flow->sections[0].block_count == 4);
    CHECK(flow->sections[0].blocks[2].kind == QW_BLOCK_TABLE);
    CHECK(flow->sections[0].blocks[2].table.cell_count == 4);
    CHECK(flow->sections[0].blocks[2].table.cells[3].row == 1);
    CHECK(flow->sections[0].blocks[3].figure.image.size == 4);
    CHECK(strcmp(flow->sections[0].blocks[3].figure.caption, "Caption") == 0);

    CHECK_OK(qw_fixed_pages(document, &page_iter));
    {
        const QwFixedPage *page = qw_fixed_page_next(document, &page_iter);
        CHECK(page != NULL);
        CHECK(page != NULL && page->block_count == 1);
        CHECK(page != NULL && page->reading_order_count == 1);
        CHECK(page != NULL && page->has_reading_order_confidence == 1);
        CHECK(page != NULL && page->blocks[0].text_run_count == 1);
        CHECK(qw_fixed_page_next(document, &page_iter) == NULL);
    }
    CHECK_OK(qw_presentation_slides(document, &slide_iter));
    {
        const QwSlide *slide = qw_slide_next(document, &slide_iter);
        CHECK(slide != NULL && slide->shape_count == 1);
        CHECK(slide != NULL && slide->shapes[0].run_count == 1);
    }
    CHECK_OK(qw_sheet_sheets(document, &sheet_iter));
    {
        const QwWorksheet *worksheet = qw_sheet_next(document, &sheet_iter);
        CHECK(worksheet != NULL && worksheet->cell_count == 1);
        CHECK(worksheet != NULL && worksheet->merge_count == 1);
        CHECK(worksheet != NULL &&
              worksheet->cells[0].kind == QW_SHEET_VALUE_NUMBER);
    }

    CHECK(qw_document_links(document, &count) != NULL && count == 1);
    CHECK(qw_document_warnings(document, &count) != NULL && count == 1);
    CHECK(qw_document_losses(document, &count) != NULL && count == 1);
    CHECK(qw_document_metadata(document)->page_count == 1);
    qw_document_metrics(document, &metrics);
    CHECK(metrics.pages == 1);
    CHECK(metrics.blocks == 4 + 1 + 1 + 1);
    CHECK(qw_document_bytes(document) > 0);
    qw_document_free(document);
}

static void check_registry(void) {
    QwError error;
    QwBuffer json;
    QwSource source;
    char format[32];
    const QwProvider *provider;

    qw_error_clear(&error);
    qw_registry_clear();
    CHECK_OK(qw_registry_register(&fake_provider, &error));
    CHECK_OK(qw_registry_register(&fake_provider, &error));
    CHECK(qw_registry_provider_count() == 1);
    CHECK(qw_registry_provider(0) == &fake_provider);
    CHECK(qw_registry_find_by_id("txt") == &fake_provider);
    CHECK(qw_registry_find_reader_for_format("TXT") == &fake_provider);
    CHECK(qw_registry_find_writer_for_target("txt") == &fake_provider);
    CHECK(qw_registry_find_reader_for_format("pdf") == NULL);

    CHECK_OK(qw_registry_format_from_extension("book.TXT", format,
                                               sizeof(format)));
    CHECK(strcmp(format, "txt") == 0);
    CHECK(qw_registry_format_from_extension("book.unknown", format,
                                            sizeof(format)) ==
          QW_STATUS_ERR_FORMAT);

    CHECK_OK(qw_registry_detect_bytes("TXT1payload", 11, format,
                                      sizeof(format)));
    CHECK(strcmp(format, "txt") == 0);
    CHECK(qw_registry_detect_bytes("other", 5, format, sizeof(format)) ==
          QW_STATUS_ERR_FORMAT);

    CHECK_OK(qw_source_memory("TXT1abc", 7, &source));
    CHECK_OK(qw_registry_detect(&source, format, sizeof(format), &error));
    CHECK(strcmp(format, "txt") == 0);
    qw_source_close(&source);

    qw_buffer_init(&json);
    CHECK_OK(qw_registry_describe_json(&json, &error));
    CHECK(json.size > 0);
    CHECK(strstr((const char *)json.data, "\"providers\"") != NULL);
    CHECK(strstr((const char *)json.data, "\"txt\"") != NULL);
    CHECK(strstr((const char *)json.data, "\"views\":[\"flow\"]") != NULL);
    CHECK(strstr((const char *)json.data,
                 "\"native_views\":[\"flow\"]") != NULL);
    CHECK(strstr((const char *)json.data,
                 "\"extensions\":[{\"extension\":\".txt\",\"format\":\"txt\"}]") !=
          NULL);
    CHECK(strstr((const char *)json.data, "\"magic\":[{\"format\":\"txt\"") !=
          NULL);
    CHECK(strstr((const char *)json.data, "\"max_inflate_ratio\"") != NULL);
    CHECK(strstr((const char *)json.data, "\"max_memory\"") != NULL);
    qw_buffer_free(&json);

    provider = qw_registry_provider(0);
    CHECK(provider != NULL && strcmp(provider->id, "txt") == 0);
}

static void check_verbs(void) {
    QwError error;
    QwReadOptions read_options;
    QwWriteOptions write_options;
    QwSource source;
    QwDocument *document = NULL;
    QwReport *report;
    QwBuffer output;
    QwSink sink;

    qw_error_clear(&error);
    qw_registry_clear();
    CHECK_OK(qw_registry_register(&fake_provider, &error));

    qw_read_options_init(&read_options);
    read_options.format_hint = "txt";
    read_options.source_path = "input.txt";
    report = qw_report_create();
    CHECK(report != NULL);

    CHECK_OK(qw_source_memory("alpha\nbeta\n", 11, &source));
    {
        int read_status = qw_read(&source, &read_options, &document, report);
        if (read_status != QW_STATUS_OK) {
            const QwError *read_error = qw_report_error(report);
            fprintf(stderr, "read failed: %d %s %s %s\n", read_status,
                    qw_status_name((QwStatus)read_status),
                    read_error != NULL ? read_error->code : "",
                    read_error != NULL ? read_error->message : "");
        }
        CHECK(read_status == QW_STATUS_OK);
    }
    qw_source_close(&source);
    CHECK(document != NULL);
    if (document == NULL) {
        qw_report_destroy(report);
        return;
    }
    CHECK(qw_document_view_count(document) == 1);
    CHECK(qw_document_flow(document)->sections[0].block_count == 2);
    CHECK(strcmp(qw_document_flow(document)->sections[0].blocks[0].runs[0].text,
                 "alpha") == 0);
    CHECK(strcmp(qw_document_id(document), "sha256:") != 0);
    CHECK(qw_document_source(document)->format != NULL);
    CHECK(qw_document_source(document)->size == 11);

    qw_write_options_init(&write_options);
    qw_buffer_init(&output);
    CHECK_OK(qw_sink_memory(&output, &sink));
    CHECK_OK(qw_write(document, "txt", &write_options, &sink, report));
    CHECK_OK(qw_sink_close(&sink));
    CHECK(output.size == 10);
    CHECK(memcmp(output.data, "alpha\nbeta", 10) == 0);
    qw_buffer_free(&output);

    /* Unsupported target. */
    qw_buffer_init(&output);
    CHECK_OK(qw_sink_memory(&output, &sink));
    CHECK(qw_write(document, "pdf", &write_options, &sink, report) ==
          QW_STATUS_ERR_UNSUPPORTED);
    CHECK(qw_report_failed(report));
    qw_buffer_free(&output);
    qw_sink_close(&sink);
    qw_document_free(document);
    qw_report_destroy(report);

    /* Convert. */
    qw_read_options_init(&read_options);
    read_options.format_hint = "txt";
    {
        QwConvertOptions convert_options;
        QwBuffer converted;
        qw_convert_options_init(&convert_options);
        convert_options.format_hint = "txt";
        qw_buffer_init(&converted);
        CHECK_OK(qw_sink_memory(&converted, &sink));
        CHECK_OK(qw_source_memory("one\ntwo", 7, &source));
        CHECK_OK(qw_convert(&source, "txt", &convert_options, &sink, NULL));
        qw_source_close(&source);
        CHECK_OK(qw_sink_close(&sink));
        CHECK(converted.size == 7);
        CHECK(memcmp(converted.data, "one\ntwo", 7) == 0);
        qw_buffer_free(&converted);
    }
}

static void add_fixed_line(QwDocumentBuilder *builder, QwFixedPage *page,
                           const char *text, double x0, double y0, double x1,
                           double y1, double font_size) {
    QwFixedBlock *block = qw_fixed_page_add_block(page, QW_FIXED_TEXT);
    QwFixedTextRun *run;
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
    run->text = qw_arena_strdup(qw_document_builder_arena(builder), text);
    run->bbox = block->bbox;
    run->font_size = font_size;
}

static void check_fixed_projection(void) {
    QwError error;
    QwDocumentBuilder *builder;
    QwDocument *fixed;
    QwFixedPage *page;
    QwWriteOptions options;
    QwBuffer output;
    QwSink sink;
    QwReport *report = qw_report_create();

    qw_error_clear(&error);
    qw_registry_clear();
    CHECK_OK(qw_registry_register(&fake_provider, &error));
    builder = qw_document_builder_create(&error);
    CHECK(builder != NULL);
    if (builder == NULL) {
        qw_report_destroy(report);
        return;
    }
    page = qw_builder_add_fixed_page(builder, 600, 800, 0);
    add_fixed_line(builder, page, "Left", 50, 100, 100, 112, 10);
    add_fixed_line(builder, page, "Right", 350, 100, 400, 112, 10);
    fixed = qw_document_builder_finish(builder, &error);
    CHECK(fixed != NULL);
    if (fixed == NULL) {
        qw_report_destroy(report);
        return;
    }
    CHECK(qw_document_flow(fixed) == NULL);
    qw_write_options_init(&options);
    qw_buffer_init(&output);
    CHECK_OK(qw_sink_memory(&output, &sink));
    CHECK_OK(qw_write(fixed, "txt", &options, &sink, report));
    CHECK_OK(qw_sink_close(&sink));
    CHECK(output.size > 0);
    CHECK(output.data != NULL &&
          strstr((const char *)output.data, "Left") != NULL);
    CHECK(output.data != NULL &&
          strstr((const char *)output.data, "Right") != NULL);
    CHECK(qw_report_loss_severity(report, QW_FEATURE_LAYOUT) ==
          QW_LOSS_STRUCTURAL);
    qw_buffer_free(&output);
    qw_document_free(fixed);
    qw_report_destroy(report);
}

static void check_cancel(void) {
    QwReadOptions options;
    QwSource source;
    QwDocument *document = NULL;
    QwReport *report = qw_report_create();
    int cancelled = 0;

    qw_registry_clear();
    {
        QwError error;
        qw_error_clear(&error);
        CHECK_OK(qw_registry_register(&fake_provider, &error));
    }
    qw_read_options_init(&options);
    options.format_hint = "txt";
    options.cancel = fake_cancel;
    options.cancel_context = &cancelled;
    cancelled = 1;
    CHECK_OK(qw_source_memory("data", 4, &source));
    CHECK(qw_read(&source, &options, &document, report) ==
          QW_STATUS_ERR_CANCELLED);
    CHECK(document == NULL);
    CHECK(qw_report_failed(report));
    qw_source_close(&source);
    qw_report_destroy(report);
}

int main(void) {
    check_arena_and_buffer();
    check_errors();
    check_io();
    check_ir();
    check_registry();
    check_verbs();
    check_cancel();
    check_fixed_projection();
    if (g_failures != 0) {
        fprintf(stderr, "%d core check(s) failed\n", g_failures);
        return 1;
    }
    printf("quirewise_core: all checks passed\n");
    return 0;
}
