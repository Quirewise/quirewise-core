#include <stdio.h>
#include <string.h>

#include "quirewise/core/serialize.h"
#include "internal.h"

/* ------------------------------------------------------------- helpers --- */

void qw_json_escape(QwBuffer *out, const char *text) {
    static const char hex[] = "0123456789abcdef";
    const unsigned char *p;

    if (text == NULL) {
        qw_buffer_append_cstr(out, "null");
        return;
    }
    qw_buffer_append_byte(out, '"');
    for (p = (const unsigned char *)text; *p != '\0'; p++) {
        switch (*p) {
        case '"':
            qw_buffer_append_cstr(out, "\\\"");
            break;
        case '\\':
            qw_buffer_append_cstr(out, "\\\\");
            break;
        case '\b':
            qw_buffer_append_cstr(out, "\\b");
            break;
        case '\f':
            qw_buffer_append_cstr(out, "\\f");
            break;
        case '\n':
            qw_buffer_append_cstr(out, "\\n");
            break;
        case '\r':
            qw_buffer_append_cstr(out, "\\r");
            break;
        case '\t':
            qw_buffer_append_cstr(out, "\\t");
            break;
        default:
            if (*p < 0x20u) {
                char escape[7];
                escape[0] = '\\';
                escape[1] = 'u';
                escape[2] = '0';
                escape[3] = '0';
                escape[4] = hex[(*p >> 4) & 0x0Fu];
                escape[5] = hex[*p & 0x0Fu];
                escape[6] = '\0';
                qw_buffer_append_cstr(out, escape);
            } else {
                qw_buffer_append_byte(out, *p);
            }
            break;
        }
    }
    qw_buffer_append_byte(out, '"');
}

void qw_json_number(QwBuffer *out, double value) {
    char buffer[64];
    size_t length;

    if (!(value == value) || value > 1e17 || value < -1e17) {
        value = 0.0;
    }
    snprintf(buffer, sizeof(buffer), "%.6f", value);
    length = strlen(buffer);
    if (strchr(buffer, '.') != NULL) {
        while (length > 1 && buffer[length - 1] == '0') {
            buffer[--length] = '\0';
        }
        if (length > 1 && buffer[length - 1] == '.') {
            buffer[--length] = '\0';
        }
    }
    if (strcmp(buffer, "-0") == 0) {
        strcpy(buffer, "0");
    }
    qw_buffer_append_cstr(out, buffer);
}

void qw_json_uint(QwBuffer *out, uint64_t value) {
    char buffer[32];
    snprintf(buffer, sizeof(buffer), "%llu", (unsigned long long)value);
    qw_buffer_append_cstr(out, buffer);
}

void qw_json_bool(QwBuffer *out, int value) {
    qw_buffer_append_cstr(out, value ? "true" : "false");
}

void qw_json_indent(QwBuffer *out, int depth) {
    int i;
    for (i = 0; i < depth; i++) {
        qw_buffer_append_cstr(out, "  ");
    }
}

/* Member prefix: newline + indent + "key": */
static void qw_member(QwBuffer *out, int depth, const char *key) {
    qw_buffer_append_byte(out, '\n');
    qw_json_indent(out, depth);
    qw_json_escape(out, key);
    qw_buffer_append_cstr(out, ": ");
}

static void qw_close_object(QwBuffer *out, int depth) {
    qw_buffer_append_byte(out, '\n');
    qw_json_indent(out, depth);
    qw_buffer_append_byte(out, '}');
}

/* --------------------------------------------------------------- style --- */

static int qw_style_is_empty(const QwTextStyle *style) {
    return style->font_family == NULL && style->font_name == NULL &&
           style->language == NULL && style->font_size == 0 &&
           style->color == 0 && style->highlight_color == 0 &&
           style->flags == 0;
}

static void qw_write_style(QwBuffer *out, int depth, const QwTextStyle *style) {
    int first = 1;
    qw_buffer_append_byte(out, '{');
    if (style->font_family != NULL) {
        qw_member(out, depth + 1, "font_family");
        qw_json_escape(out, style->font_family);
        first = 0;
    }
    if (style->font_name != NULL) {
        if (!first) {
            qw_buffer_append_byte(out, ',');
        }
        qw_member(out, depth + 1, "font_name");
        qw_json_escape(out, style->font_name);
        first = 0;
    }
    if (style->language != NULL) {
        if (!first) {
            qw_buffer_append_byte(out, ',');
        }
        qw_member(out, depth + 1, "language");
        qw_json_escape(out, style->language);
        first = 0;
    }
    if (style->font_size > 0) {
        if (!first) {
            qw_buffer_append_byte(out, ',');
        }
        qw_member(out, depth + 1, "font_size");
        qw_json_number(out, style->font_size);
        first = 0;
    }
    if (style->color != 0) {
        if (!first) {
            qw_buffer_append_byte(out, ',');
        }
        qw_member(out, depth + 1, "color");
        qw_buffer_appendf(out, "\"#%08lx\"", (unsigned long)style->color);
        first = 0;
    }
    if (style->highlight_color != 0) {
        if (!first) {
            qw_buffer_append_byte(out, ',');
        }
        qw_member(out, depth + 1, "highlight_color");
        qw_buffer_appendf(out, "\"#%08lx\"", (unsigned long)style->highlight_color);
        first = 0;
    }
    if (style->flags != 0) {
        static const char *const names[] = {
            "bold", "italic", "underline", "strikethrough",
            "superscript", "subscript", "small_caps", "code"};
        size_t i;
        if (!first) {
            qw_buffer_append_byte(out, ',');
        }
        qw_member(out, depth + 1, "flags");
        qw_buffer_append_byte(out, '[');
        {
            int emitted = 0;
            for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
                if (style->flags & (1u << i)) {
                    if (emitted) {
                        qw_buffer_append_byte(out, ',');
                    }
                    emitted = 1;
                    qw_json_escape(out, names[i]);
                }
            }
        }
        qw_buffer_append_byte(out, ']');
    }
    qw_close_object(out, depth);
}

/* ---------------------------------------------------------------- bbox --- */

static void qw_write_bbox(QwBuffer *out, int depth, const QwBBox *bbox) {
    qw_buffer_append_byte(out, '[');
    qw_json_number(out, bbox->x0);
    qw_buffer_append_byte(out, ',');
    qw_json_number(out, bbox->y0);
    qw_buffer_append_byte(out, ',');
    qw_json_number(out, bbox->x1);
    qw_buffer_append_byte(out, ',');
    qw_json_number(out, bbox->y1);
    qw_buffer_append_byte(out, ']');
    (void)depth;
}

/* ----------------------------------------------------------------- run --- */

static void qw_write_run(QwBuffer *out, int depth, const QwRun *run) {
    qw_buffer_append_byte(out, '{');
    qw_member(out, depth + 1, "text");
    qw_json_escape(out, run->text != NULL ? run->text : "");
    if (!qw_style_is_empty(&run->style)) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "style");
        qw_write_style(out, depth + 1, &run->style);
    }
    if (run->href != NULL) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "href");
        qw_json_escape(out, run->href);
    }
    if (run->has_bbox) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "bbox");
        qw_write_bbox(out, depth + 1, &run->bbox);
    }
    if (run->has_confidence) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "confidence");
        qw_json_number(out, run->confidence);
    }
    qw_close_object(out, depth);
}

static void qw_write_runs(QwBuffer *out, int depth, const QwRun *runs, size_t count) {
    size_t i;
    qw_buffer_append_byte(out, '[');
    for (i = 0; i < count; i++) {
        if (i > 0) {
            qw_buffer_append_byte(out, ',');
        }
        qw_buffer_append_byte(out, '\n');
        qw_json_indent(out, depth + 1);
        qw_write_run(out, depth + 1, &runs[i]);
    }
    if (count > 0) {
        qw_buffer_append_byte(out, '\n');
        qw_json_indent(out, depth);
    }
    qw_buffer_append_byte(out, ']');
}

/* --------------------------------------------------------------- image --- */

static void qw_write_image(QwBuffer *out, int depth, const QwImage *image) {
    int first = 1;
    qw_buffer_append_byte(out, '{');
    if (image->media_type != NULL) {
        qw_member(out, depth + 1, "media_type");
        qw_json_escape(out, image->media_type);
        first = 0;
    }
    if (image->name != NULL) {
        if (!first) {
            qw_buffer_append_byte(out, ',');
        }
        qw_member(out, depth + 1, "name");
        qw_json_escape(out, image->name);
        first = 0;
    }
    if (image->href != NULL) {
        if (!first) {
            qw_buffer_append_byte(out, ',');
        }
        qw_member(out, depth + 1, "href");
        qw_json_escape(out, image->href);
        first = 0;
    }
    if (image->pixel_width > 0 || image->pixel_height > 0) {
        if (!first) {
            qw_buffer_append_byte(out, ',');
        }
        qw_member(out, depth + 1, "pixel_width");
        qw_json_uint(out, image->pixel_width);
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "pixel_height");
        qw_json_uint(out, image->pixel_height);
        first = 0;
    }
    if (image->alt != NULL) {
        if (!first) {
            qw_buffer_append_byte(out, ',');
        }
        qw_member(out, depth + 1, "alt");
        qw_json_escape(out, image->alt);
        first = 0;
    }
    if (image->data != NULL && image->size > 0) {
        if (!first) {
            qw_buffer_append_byte(out, ',');
        }
        qw_member(out, depth + 1, "data_base64");
        qw_buffer_append_byte(out, '"');
        qw_base64_encode_append(out, image->data, image->size);
        qw_buffer_append_byte(out, '"');
        first = 0;
    }
    qw_close_object(out, depth);
}

/* --------------------------------------------------------------- table --- */

static void qw_write_cell(QwBuffer *out, int depth, const QwCell *cell) {
    qw_buffer_append_byte(out, '{');
    qw_member(out, depth + 1, "row");
    qw_json_uint(out, cell->row);
    qw_buffer_append_byte(out, ',');
    qw_member(out, depth + 1, "column");
    qw_json_uint(out, cell->column);
    if (cell->row_span > 1) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "row_span");
        qw_json_uint(out, cell->row_span);
    }
    if (cell->column_span > 1) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "column_span");
        qw_json_uint(out, cell->column_span);
    }
    if (cell->is_header) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "header");
        qw_json_bool(out, 1);
    }
    if (cell->text != NULL) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "text");
        qw_json_escape(out, cell->text);
    }
    if (cell->run_count > 0) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "runs");
        qw_write_runs(out, depth + 1, cell->runs, cell->run_count);
    }
    if (cell->has_bbox) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "bbox");
        qw_write_bbox(out, depth + 1, &cell->bbox);
    }
    qw_close_object(out, depth);
}

static void qw_write_table(QwBuffer *out, int depth, const QwTable *table) {
    size_t i;
    int emitted = 0;
    qw_buffer_append_byte(out, '{');
    qw_member(out, depth + 1, "rows");
    qw_json_uint(out, table->row_count);
    qw_buffer_append_byte(out, ',');
    qw_member(out, depth + 1, "columns");
    qw_json_uint(out, table->column_count);
    if (table->has_header) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "header");
        qw_json_bool(out, 1);
    }
    if (table->has_bbox) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "bbox");
        qw_write_bbox(out, depth + 1, &table->bbox);
    }
    if (table->has_confidence) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "confidence");
        qw_json_number(out, table->confidence);
    }
    qw_buffer_append_byte(out, ',');
    qw_member(out, depth + 1, "cells");
    qw_buffer_append_byte(out, '[');
    for (i = 0; i < table->cell_count; i++) {
        if (emitted) {
            qw_buffer_append_byte(out, ',');
        }
        emitted = 1;
        qw_buffer_append_byte(out, '\n');
        qw_json_indent(out, depth + 2);
        qw_write_cell(out, depth + 2, &table->cells[i]);
    }
    if (table->cell_count > 0) {
        qw_buffer_append_byte(out, '\n');
        qw_json_indent(out, depth + 1);
    }
    qw_buffer_append_byte(out, ']');
    qw_close_object(out, depth);
}

/* ---------------------------------------------------------------- flow --- */

static void qw_write_list(QwBuffer *out, int depth, const QwListInfo *list) {
    qw_buffer_append_byte(out, '{');
    qw_member(out, depth + 1, "kind");
    qw_json_escape(out, list->kind == QW_LIST_ORDERED ? "ordered" : "unordered");
    qw_buffer_append_byte(out, ',');
    qw_member(out, depth + 1, "level");
    qw_json_uint(out, (uint64_t)(list->level > 0 ? list->level : 1));
    if (list->marker != NULL) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "marker");
        qw_json_escape(out, list->marker);
    }
    if (list->ordinal > 0) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "ordinal");
        qw_json_uint(out, list->ordinal);
    }
    qw_close_object(out, depth);
}

static void qw_write_block(QwBuffer *out, int depth, const QwBlock *block) {
    qw_buffer_append_byte(out, '{');
    if (block->id != NULL) {
        qw_member(out, depth + 1, "id");
        qw_json_escape(out, block->id);
        qw_buffer_append_byte(out, ',');
    }
    qw_member(out, depth + 1, "type");
    qw_json_escape(out, qw_block_kind_name(block->kind));
    if (block->kind == QW_BLOCK_HEADING) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "level");
        qw_json_uint(out, (uint64_t)(block->heading_level > 0
                                         ? block->heading_level
                                         : 1));
    }
    if (block->kind == QW_BLOCK_LIST) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "list");
        qw_write_list(out, depth + 1, &block->list);
    }
    if (block->kind == QW_BLOCK_CODE && block->language != NULL) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "language");
        qw_json_escape(out, block->language);
    }
    if (block->run_count > 0) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "runs");
        qw_write_runs(out, depth + 1, block->runs, block->run_count);
    }
    if (block->kind == QW_BLOCK_TABLE) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "table");
        qw_write_table(out, depth + 1, &block->table);
    }
    if (block->kind == QW_BLOCK_FIGURE) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "figure");
        qw_write_image(out, depth + 1, &block->figure.image);
        if (block->figure.caption != NULL) {
            qw_buffer_append_byte(out, ',');
            qw_member(out, depth + 1, "caption");
            qw_json_escape(out, block->figure.caption);
        }
    }
    if (block->has_bbox) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "bbox");
        qw_write_bbox(out, depth + 1, &block->bbox);
    }
    if (block->has_confidence) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "confidence");
        qw_json_number(out, block->confidence);
    }
    qw_close_object(out, depth);
}

static void qw_write_flow(QwBuffer *out, int depth, const QwFlowView *flow) {
    size_t i;
    size_t j;
    qw_buffer_append_byte(out, '{');
    qw_member(out, depth + 1, "sections");
    qw_buffer_append_byte(out, '[');
    for (i = 0; i < flow->section_count; i++) {
        const QwSection *section = &flow->sections[i];
        if (i > 0) {
            qw_buffer_append_byte(out, ',');
        }
        qw_buffer_append_byte(out, '\n');
        qw_json_indent(out, depth + 2);
        qw_buffer_append_byte(out, '{');
        qw_member(out, depth + 3, "id");
        qw_json_escape(out, section->id);
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 3, "blocks");
        qw_buffer_append_byte(out, '[');
        for (j = 0; j < section->block_count; j++) {
            if (j > 0) {
                qw_buffer_append_byte(out, ',');
            }
            qw_buffer_append_byte(out, '\n');
            qw_json_indent(out, depth + 4);
            qw_write_block(out, depth + 4, &section->blocks[j]);
        }
        if (section->block_count > 0) {
            qw_buffer_append_byte(out, '\n');
            qw_json_indent(out, depth + 3);
        }
        qw_buffer_append_byte(out, ']');
        qw_close_object(out, depth + 2);
    }
    if (flow->section_count > 0) {
        qw_buffer_append_byte(out, '\n');
        qw_json_indent(out, depth + 1);
    }
    qw_buffer_append_byte(out, ']');
    qw_close_object(out, depth);
}

/* --------------------------------------------------------------- fixed --- */

static void qw_write_matrix(QwBuffer *out, int depth, const QwMatrix *matrix) {
    qw_buffer_append_byte(out, '[');
    qw_json_number(out, matrix->a);
    qw_buffer_append_byte(out, ',');
    qw_json_number(out, matrix->b);
    qw_buffer_append_byte(out, ',');
    qw_json_number(out, matrix->c);
    qw_buffer_append_byte(out, ',');
    qw_json_number(out, matrix->d);
    qw_buffer_append_byte(out, ',');
    qw_json_number(out, matrix->e);
    qw_buffer_append_byte(out, ',');
    qw_json_number(out, matrix->f);
    qw_buffer_append_byte(out, ']');
    (void)depth;
}

static void qw_write_fixed_text_run(QwBuffer *out, int depth,
                                    const QwFixedTextRun *run) {
    qw_buffer_append_byte(out, '{');
    qw_member(out, depth + 1, "text");
    qw_json_escape(out, run->text != NULL ? run->text : "");
    qw_buffer_append_byte(out, ',');
    qw_member(out, depth + 1, "bbox");
    qw_write_bbox(out, depth + 1, &run->bbox);
    if (run->font_name != NULL) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "font_name");
        qw_json_escape(out, run->font_name);
    }
    if (run->font_size > 0) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "font_size");
        qw_json_number(out, run->font_size);
    }
    if (run->color != 0) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "color");
        qw_buffer_appendf(out, "\"#%08lx\"", (unsigned long)run->color);
    }
    if (run->has_transform) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "transform");
        qw_write_matrix(out, depth + 1, &run->transform);
    }
    qw_close_object(out, depth);
}

static void qw_write_fixed_block(QwBuffer *out, int depth,
                                 const QwFixedBlock *block) {
    size_t i;
    qw_buffer_append_byte(out, '{');
    if (block->id != NULL) {
        qw_member(out, depth + 1, "id");
        qw_json_escape(out, block->id);
        qw_buffer_append_byte(out, ',');
    }
    qw_member(out, depth + 1, "type");
    switch (block->kind) {
    case QW_FIXED_TEXT:
        qw_json_escape(out, "text");
        break;
    case QW_FIXED_IMAGE:
        qw_json_escape(out, "image");
        break;
    case QW_FIXED_PATH:
        qw_json_escape(out, "path");
        break;
    case QW_FIXED_TABLE:
        qw_json_escape(out, "table");
        break;
    default:
        qw_json_escape(out, "text");
        break;
    }
    qw_buffer_append_byte(out, ',');
    qw_member(out, depth + 1, "bbox");
    qw_write_bbox(out, depth + 1, &block->bbox);
    if (block->layer != 0) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "layer");
        qw_json_uint(out, (uint64_t)(block->layer < 0 ? 0 : block->layer));
    }
    if (block->kind == QW_FIXED_TEXT && block->text_run_count > 0) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "text_runs");
        qw_buffer_append_byte(out, '[');
        for (i = 0; i < block->text_run_count; i++) {
            if (i > 0) {
                qw_buffer_append_byte(out, ',');
            }
            qw_buffer_append_byte(out, '\n');
            qw_json_indent(out, depth + 2);
            qw_write_fixed_text_run(out, depth + 2, &block->text_runs[i]);
        }
        if (block->text_run_count > 0) {
            qw_buffer_append_byte(out, '\n');
            qw_json_indent(out, depth + 1);
        }
        qw_buffer_append_byte(out, ']');
    }
    if (block->kind == QW_FIXED_IMAGE) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "image");
        qw_write_image(out, depth + 1, &block->image);
    }
    if (block->kind == QW_FIXED_TABLE && block->has_table) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "table");
        qw_write_table(out, depth + 1, &block->table);
    }
    if (block->kind == QW_FIXED_PATH) {
        if (block->path_data != NULL) {
            qw_buffer_append_byte(out, ',');
            qw_member(out, depth + 1, "path");
            qw_json_escape(out, block->path_data);
        }
        if (block->stroke_color != 0) {
            qw_buffer_append_byte(out, ',');
            qw_member(out, depth + 1, "stroke_color");
            qw_buffer_appendf(out, "\"#%08lx\"", (unsigned long)block->stroke_color);
        }
        if (block->fill_color != 0) {
            qw_buffer_append_byte(out, ',');
            qw_member(out, depth + 1, "fill_color");
            qw_buffer_appendf(out, "\"#%08lx\"", (unsigned long)block->fill_color);
        }
        if (block->line_width > 0) {
            qw_buffer_append_byte(out, ',');
            qw_member(out, depth + 1, "line_width");
            qw_json_number(out, block->line_width);
        }
    }
    if (block->has_confidence) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "confidence");
        qw_json_number(out, block->confidence);
    }
    qw_close_object(out, depth);
}

static void qw_write_fixed_page(QwBuffer *out, int depth,
                                const QwFixedPage *page) {
    size_t i;
    qw_buffer_append_byte(out, '{');
    qw_member(out, depth + 1, "index");
    qw_json_uint(out, page->index);
    qw_buffer_append_byte(out, ',');
    qw_member(out, depth + 1, "width");
    qw_json_number(out, page->width);
    qw_buffer_append_byte(out, ',');
    qw_member(out, depth + 1, "height");
    qw_json_number(out, page->height);
    if (page->rotation != 0) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "rotation");
        qw_json_uint(out, (uint64_t)page->rotation);
    }
    qw_buffer_append_byte(out, ',');
    qw_member(out, depth + 1, "blocks");
    qw_buffer_append_byte(out, '[');
    for (i = 0; i < page->block_count; i++) {
        if (i > 0) {
            qw_buffer_append_byte(out, ',');
        }
        qw_buffer_append_byte(out, '\n');
        qw_json_indent(out, depth + 2);
        qw_write_fixed_block(out, depth + 2, &page->blocks[i]);
    }
    if (page->block_count > 0) {
        qw_buffer_append_byte(out, '\n');
        qw_json_indent(out, depth + 1);
    }
    qw_buffer_append_byte(out, ']');
    if (page->reading_order_count > 0) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "reading_order");
        qw_buffer_append_byte(out, '[');
        for (i = 0; i < page->reading_order_count; i++) {
            if (i > 0) {
                qw_buffer_append_byte(out, ',');
            }
            qw_json_uint(out, page->reading_order[i]);
        }
        qw_buffer_append_byte(out, ']');
        if (page->has_reading_order_confidence) {
            qw_buffer_append_byte(out, ',');
            qw_member(out, depth + 1, "reading_order_confidence");
            qw_json_number(out, page->reading_order_confidence);
        }
    }
    qw_close_object(out, depth);
}

static void qw_write_fixed(QwBuffer *out, int depth, const QwFixedView *fixed) {
    size_t i;
    qw_buffer_append_byte(out, '{');
    qw_member(out, depth + 1, "pages");
    qw_buffer_append_byte(out, '[');
    for (i = 0; i < fixed->page_count; i++) {
        if (i > 0) {
            qw_buffer_append_byte(out, ',');
        }
        qw_buffer_append_byte(out, '\n');
        qw_json_indent(out, depth + 2);
        qw_write_fixed_page(out, depth + 2, &fixed->pages[i]);
    }
    if (fixed->page_count > 0) {
        qw_buffer_append_byte(out, '\n');
        qw_json_indent(out, depth + 1);
    }
    qw_buffer_append_byte(out, ']');
    qw_close_object(out, depth);
}

/* -------------------------------------------------------- presentation --- */

static void qw_write_shape(QwBuffer *out, int depth, const QwShape *shape) {
    qw_buffer_append_byte(out, '{');
    if (shape->id != NULL) {
        qw_member(out, depth + 1, "id");
        qw_json_escape(out, shape->id);
        qw_buffer_append_byte(out, ',');
    }
    qw_member(out, depth + 1, "type");
    switch (shape->kind) {
    case QW_SHAPE_TEXT:
        qw_json_escape(out, "text");
        break;
    case QW_SHAPE_IMAGE:
        qw_json_escape(out, "image");
        break;
    case QW_SHAPE_TABLE:
        qw_json_escape(out, "table");
        break;
    case QW_SHAPE_CHART:
        qw_json_escape(out, "chart");
        break;
    case QW_SHAPE_PATH:
        qw_json_escape(out, "path");
        break;
    default:
        qw_json_escape(out, "text");
        break;
    }
    if (shape->name != NULL) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "name");
        qw_json_escape(out, shape->name);
    }
    if (shape->has_bbox) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "bbox");
        qw_write_bbox(out, depth + 1, &shape->bbox);
    }
    if (shape->z_order != 0) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "z_order");
        qw_json_uint(out, (uint64_t)(shape->z_order < 0 ? 0 : shape->z_order));
    }
    if (shape->run_count > 0) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "runs");
        qw_write_runs(out, depth + 1, shape->runs, shape->run_count);
    }
    if (shape->kind == QW_SHAPE_IMAGE) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "image");
        qw_write_image(out, depth + 1, &shape->image);
    }
    if (shape->kind == QW_SHAPE_TABLE && shape->has_table) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "table");
        qw_write_table(out, depth + 1, &shape->table);
    }
    if (shape->kind == QW_SHAPE_CHART) {
        if (shape->chart_kind != NULL) {
            qw_buffer_append_byte(out, ',');
            qw_member(out, depth + 1, "chart_kind");
            qw_json_escape(out, shape->chart_kind);
        }
        if (shape->chart_title != NULL) {
            qw_buffer_append_byte(out, ',');
            qw_member(out, depth + 1, "chart_title");
            qw_json_escape(out, shape->chart_title);
        }
    }
    if (shape->kind == QW_SHAPE_PATH && shape->path_data != NULL) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "path");
        qw_json_escape(out, shape->path_data);
    }
    if (shape->fill_color != 0) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "fill_color");
        qw_buffer_appendf(out, "\"#%08lx\"", (unsigned long)shape->fill_color);
    }
    if (shape->stroke_color != 0) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "stroke_color");
        qw_buffer_appendf(out, "\"#%08lx\"", (unsigned long)shape->stroke_color);
    }
    qw_close_object(out, depth);
}

static void qw_write_slide(QwBuffer *out, int depth, const QwSlide *slide) {
    size_t i;
    qw_buffer_append_byte(out, '{');
    qw_member(out, depth + 1, "index");
    qw_json_uint(out, slide->index);
    qw_buffer_append_byte(out, ',');
    qw_member(out, depth + 1, "width");
    qw_json_number(out, slide->width);
    qw_buffer_append_byte(out, ',');
    qw_member(out, depth + 1, "height");
    qw_json_number(out, slide->height);
    if (slide->notes != NULL) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "notes");
        qw_json_escape(out, slide->notes);
    }
    qw_buffer_append_byte(out, ',');
    qw_member(out, depth + 1, "shapes");
    qw_buffer_append_byte(out, '[');
    for (i = 0; i < slide->shape_count; i++) {
        if (i > 0) {
            qw_buffer_append_byte(out, ',');
        }
        qw_buffer_append_byte(out, '\n');
        qw_json_indent(out, depth + 2);
        qw_write_shape(out, depth + 2, &slide->shapes[i]);
    }
    if (slide->shape_count > 0) {
        qw_buffer_append_byte(out, '\n');
        qw_json_indent(out, depth + 1);
    }
    qw_buffer_append_byte(out, ']');
    qw_close_object(out, depth);
}

static void qw_write_presentation(QwBuffer *out, int depth,
                                  const QwPresentationView *presentation) {
    size_t i;
    qw_buffer_append_byte(out, '{');
    qw_member(out, depth + 1, "slides");
    qw_buffer_append_byte(out, '[');
    for (i = 0; i < presentation->slide_count; i++) {
        if (i > 0) {
            qw_buffer_append_byte(out, ',');
        }
        qw_buffer_append_byte(out, '\n');
        qw_json_indent(out, depth + 2);
        qw_write_slide(out, depth + 2, &presentation->slides[i]);
    }
    if (presentation->slide_count > 0) {
        qw_buffer_append_byte(out, '\n');
        qw_json_indent(out, depth + 1);
    }
    qw_buffer_append_byte(out, ']');
    qw_close_object(out, depth);
}

/* --------------------------------------------------------------- sheet --- */

static void qw_write_cell_style(QwBuffer *out, int depth,
                                const QwCellStyle *style) {
    int first = 1;
    qw_buffer_append_byte(out, '{');
    if (style->number_format != NULL) {
        qw_member(out, depth + 1, "number_format");
        qw_json_escape(out, style->number_format);
        first = 0;
    }
    if (style->bold) {
        if (!first) {
            qw_buffer_append_byte(out, ',');
        }
        qw_member(out, depth + 1, "bold");
        qw_json_bool(out, 1);
        first = 0;
    }
    if (style->italic) {
        if (!first) {
            qw_buffer_append_byte(out, ',');
        }
        qw_member(out, depth + 1, "italic");
        qw_json_bool(out, 1);
        first = 0;
    }
    if (style->font_color != 0) {
        if (!first) {
            qw_buffer_append_byte(out, ',');
        }
        qw_member(out, depth + 1, "font_color");
        qw_buffer_appendf(out, "\"#%08lx\"", (unsigned long)style->font_color);
        first = 0;
    }
    if (style->fill_color != 0) {
        if (!first) {
            qw_buffer_append_byte(out, ',');
        }
        qw_member(out, depth + 1, "fill_color");
        qw_buffer_appendf(out, "\"#%08lx\"", (unsigned long)style->fill_color);
        first = 0;
    }
    if (style->alignment != QW_ALIGN_DEFAULT) {
        if (!first) {
            qw_buffer_append_byte(out, ',');
        }
        qw_member(out, depth + 1, "alignment");
        qw_json_escape(out, style->alignment == QW_ALIGN_LEFT
                                ? "left"
                                : (style->alignment == QW_ALIGN_CENTER ? "center"
                                                                      : "right"));
        first = 0;
    }
    qw_close_object(out, depth);
}

static void qw_write_sheet_cell(QwBuffer *out, int depth,
                                const QwSheetCell *cell) {
    static const char *const kind_names[] = {"empty",   "text", "number",
                                             "boolean", "error", "date"};
    qw_buffer_append_byte(out, '{');
    qw_member(out, depth + 1, "row");
    qw_json_uint(out, cell->row);
    qw_buffer_append_byte(out, ',');
    qw_member(out, depth + 1, "column");
    qw_json_uint(out, cell->column);
    qw_buffer_append_byte(out, ',');
    qw_member(out, depth + 1, "kind");
    qw_json_escape(out,
                   kind_names[(unsigned)cell->kind <= 5u ? (unsigned)cell->kind
                                                         : 0u]);
    if (cell->text != NULL) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "text");
        qw_json_escape(out, cell->text);
    }
    if (cell->kind == QW_SHEET_VALUE_NUMBER) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "number");
        qw_json_number(out, cell->number);
    }
    if (cell->kind == QW_SHEET_VALUE_BOOLEAN) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "boolean");
        qw_json_bool(out, cell->boolean);
    }
    if (cell->formula != NULL) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "formula");
        qw_json_escape(out, cell->formula);
    }
    if (cell->row_span > 1) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "row_span");
        qw_json_uint(out, cell->row_span);
    }
    if (cell->column_span > 1) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "column_span");
        qw_json_uint(out, cell->column_span);
    }
    if (cell->style.number_format != NULL || cell->style.bold ||
        cell->style.italic || cell->style.font_color != 0 ||
        cell->style.fill_color != 0 ||
        cell->style.alignment != QW_ALIGN_DEFAULT) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "style");
        qw_write_cell_style(out, depth + 1, &cell->style);
    }
    qw_close_object(out, depth);
}

static void qw_write_worksheet(QwBuffer *out, int depth,
                               const QwWorksheet *worksheet) {
    size_t i;
    qw_buffer_append_byte(out, '{');
    qw_member(out, depth + 1, "name");
    qw_json_escape(out, worksheet->name != NULL ? worksheet->name : "Sheet1");
    qw_buffer_append_byte(out, ',');
    qw_member(out, depth + 1, "rows");
    qw_json_uint(out, worksheet->row_count);
    qw_buffer_append_byte(out, ',');
    qw_member(out, depth + 1, "columns");
    qw_json_uint(out, worksheet->column_count);
    qw_buffer_append_byte(out, ',');
    qw_member(out, depth + 1, "cells");
    qw_buffer_append_byte(out, '[');
    for (i = 0; i < worksheet->cell_count; i++) {
        if (i > 0) {
            qw_buffer_append_byte(out, ',');
        }
        qw_buffer_append_byte(out, '\n');
        qw_json_indent(out, depth + 2);
        qw_write_sheet_cell(out, depth + 2, &worksheet->cells[i]);
    }
    if (worksheet->cell_count > 0) {
        qw_buffer_append_byte(out, '\n');
        qw_json_indent(out, depth + 1);
    }
    qw_buffer_append_byte(out, ']');
    if (worksheet->merge_count > 0) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "merges");
        qw_buffer_append_byte(out, '[');
        for (i = 0; i < worksheet->merge_count; i++) {
            const QwCellRange *range = &worksheet->merges[i];
            if (i > 0) {
                qw_buffer_append_byte(out, ',');
            }
            qw_buffer_append_byte(out, '[');
            qw_json_uint(out, range->first_row);
            qw_buffer_append_byte(out, ',');
            qw_json_uint(out, range->last_row);
            qw_buffer_append_byte(out, ',');
            qw_json_uint(out, range->first_column);
            qw_buffer_append_byte(out, ',');
            qw_json_uint(out, range->last_column);
            qw_buffer_append_byte(out, ']');
        }
        qw_buffer_append_byte(out, ']');
    }
    qw_close_object(out, depth);
}

static void qw_write_sheet(QwBuffer *out, int depth,
                           const QwSheetView *sheet) {
    size_t i;
    qw_buffer_append_byte(out, '{');
    qw_member(out, depth + 1, "worksheets");
    qw_buffer_append_byte(out, '[');
    for (i = 0; i < sheet->worksheet_count; i++) {
        if (i > 0) {
            qw_buffer_append_byte(out, ',');
        }
        qw_buffer_append_byte(out, '\n');
        qw_json_indent(out, depth + 2);
        qw_write_worksheet(out, depth + 2, &sheet->worksheets[i]);
    }
    if (sheet->worksheet_count > 0) {
        qw_buffer_append_byte(out, '\n');
        qw_json_indent(out, depth + 1);
    }
    qw_buffer_append_byte(out, ']');
    qw_close_object(out, depth);
}

/* -------------------------------------------------------------- links ---- */

static void qw_write_link(QwBuffer *out, int depth, const QwLink *link) {
    static const char *const kind_names[] = {"flow_to_fixed",
                                             "flow_table_to_sheet",
                                             "slide_to_fixed"};
    qw_buffer_append_byte(out, '{');
    qw_member(out, depth + 1, "kind");
    qw_json_escape(out, kind_names[(unsigned)link->kind <= 2u
                                       ? (unsigned)link->kind
                                       : 0u]);
    if (link->flow_block_id != NULL) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "flow_block_id");
        qw_json_escape(out, link->flow_block_id);
    }
    if (link->has_fixed_page) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "fixed_page");
        qw_json_uint(out, link->fixed_page);
    }
    if (link->has_slide_index) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "slide_index");
        qw_json_uint(out, link->slide_index);
    }
    if (link->has_bbox) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "bbox");
        qw_write_bbox(out, depth + 1, &link->bbox);
    }
    if (link->sheet_name != NULL) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "sheet_name");
        qw_json_escape(out, link->sheet_name);
    }
    if (link->kind == QW_LINK_FLOW_TABLE_TO_SHEET ||
        link->range.first_row != 0 || link->range.last_row != 0 ||
        link->range.first_column != 0 || link->range.last_column != 0) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "range");
        qw_buffer_append_byte(out, '[');
        qw_json_uint(out, link->range.first_row);
        qw_buffer_append_byte(out, ',');
        qw_json_uint(out, link->range.last_row);
        qw_buffer_append_byte(out, ',');
        qw_json_uint(out, link->range.first_column);
        qw_buffer_append_byte(out, ',');
        qw_json_uint(out, link->range.last_column);
        qw_buffer_append_byte(out, ']');
    }
    qw_close_object(out, depth);
}

/* ---------------------------------------------------------- provenance --- */

static void qw_write_provenance(QwBuffer *out, int depth,
                                const QwProvenance *provenance) {
    size_t i;
    qw_buffer_append_byte(out, '{');
    qw_member(out, depth + 1, "reader_id");
    qw_json_escape(out, provenance->reader_id);
    qw_buffer_append_byte(out, ',');
    qw_member(out, depth + 1, "reader_version");
    qw_json_escape(out, provenance->reader_version);
    qw_buffer_append_byte(out, ',');
    qw_member(out, depth + 1, "options_hash");
    qw_json_escape(out, provenance->options_hash);
    if (provenance->has_confidence) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "confidence");
        qw_json_number(out, provenance->confidence);
    }
    if (provenance->range_count > 0) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, depth + 1, "ranges");
        qw_buffer_append_byte(out, '[');
        for (i = 0; i < provenance->range_count; i++) {
            if (i > 0) {
                qw_buffer_append_byte(out, ',');
            }
            qw_buffer_append_byte(out, '[');
            qw_json_uint(out, provenance->ranges[i].offset);
            qw_buffer_append_byte(out, ',');
            qw_json_uint(out, provenance->ranges[i].size);
            qw_buffer_append_byte(out, ']');
        }
        qw_buffer_append_byte(out, ']');
    }
    qw_close_object(out, depth);
}

static void qw_write_metadata(QwBuffer *out, int depth, const QwMetadata *metadata) {
    int first = 1;
    qw_buffer_append_byte(out, '{');
#define QW_META_STRING(field, key)                                             \
    do {                                                                       \
        if (metadata->field != NULL) {                                         \
            if (!first) {                                                      \
                qw_buffer_append_byte(out, ',');                               \
            }                                                                  \
            qw_member(out, depth + 1, key);                                    \
            qw_json_escape(out, metadata->field);                              \
            first = 0;                                                         \
        }                                                                      \
    } while (0)
    QW_META_STRING(title, "title");
    QW_META_STRING(author, "author");
    QW_META_STRING(subject, "subject");
    QW_META_STRING(keywords, "keywords");
    QW_META_STRING(language, "language");
    QW_META_STRING(creator, "creator");
    QW_META_STRING(producer, "producer");
    QW_META_STRING(created, "created");
    QW_META_STRING(modified, "modified");
#undef QW_META_STRING
    if (metadata->has_page_count) {
        if (!first) {
            qw_buffer_append_byte(out, ',');
        }
        qw_member(out, depth + 1, "page_count");
        qw_json_uint(out, metadata->page_count);
    }
    qw_close_object(out, depth);
}
/* -------------------------------------------------------------- top ------ */

QwStatus qw_document_serialize(const QwDocument *document, const char *format,
                          QwBuffer *out) {
    size_t i;

    if (document == NULL || out == NULL) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (format != NULL && !qw_string_equal(format, QW_IR_FORMAT_JSON)) {
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }

    qw_buffer_append_cstr(out, "{");
    qw_member(out, 1, "schema_version");
    qw_json_escape(out, qw_document_schema_version(document));
    qw_buffer_append_byte(out, ',');
    qw_member(out, 1, "id");
    qw_json_escape(out, document->id != NULL ? document->id : "");

    qw_buffer_append_byte(out, ',');
    qw_member(out, 1, "source");
    qw_buffer_append_byte(out, '{');
    qw_member(out, 2, "format");
    qw_json_escape(out, document->source.format != NULL ? document->source.format
                                                        : "");
    qw_buffer_append_byte(out, ',');
    qw_member(out, 2, "size");
    qw_json_uint(out, document->source.size);
    if (document->source.path != NULL) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, 2, "path");
        qw_json_escape(out, document->source.path);
    }
    if (document->source.sha256 != NULL) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, 2, "sha256");
        qw_json_escape(out, document->source.sha256);
    }
    qw_close_object(out, 1);

    {
        const QwMetadata *metadata = &document->metadata;
        if (metadata->title != NULL || metadata->author != NULL ||
            metadata->subject != NULL || metadata->keywords != NULL ||
            metadata->language != NULL || metadata->creator != NULL ||
            metadata->producer != NULL || metadata->created != NULL ||
            metadata->modified != NULL || metadata->has_page_count) {
            qw_buffer_append_byte(out, ',');
            qw_member(out, 1, "metadata");
            qw_write_metadata(out, 1, metadata);
        }
    }

    qw_buffer_append_byte(out, ',');
    qw_member(out, 1, "views");
    qw_buffer_append_byte(out, '{');
    {
        int emitted = 0;
        if (document->view_mask & QW_VIEW_MASK(QW_VIEW_FLOW)) {
            qw_member(out, 2, "flow");
            qw_write_flow(out, 2, &document->flow);
            emitted = 1;
        }
        if (document->view_mask & QW_VIEW_MASK(QW_VIEW_FIXED)) {
            if (emitted) {
                qw_buffer_append_byte(out, ',');
            }
            qw_member(out, 2, "fixed");
            qw_write_fixed(out, 2, &document->fixed);
            emitted = 1;
        }
        if (document->view_mask & QW_VIEW_MASK(QW_VIEW_PRESENTATION)) {
            if (emitted) {
                qw_buffer_append_byte(out, ',');
            }
            qw_member(out, 2, "presentation");
            qw_write_presentation(out, 2, &document->presentation);
            emitted = 1;
        }
        if (document->view_mask & QW_VIEW_MASK(QW_VIEW_SHEET)) {
            if (emitted) {
                qw_buffer_append_byte(out, ',');
            }
            qw_member(out, 2, "sheet");
            qw_write_sheet(out, 2, &document->sheet);
            emitted = 1;
        }
    }
    qw_close_object(out, 1);

    qw_buffer_append_byte(out, ',');
    qw_member(out, 1, "links");
    qw_buffer_append_byte(out, '[');
    for (i = 0; i < document->link_count; i++) {
        if (i > 0) {
            qw_buffer_append_byte(out, ',');
        }
        qw_buffer_append_byte(out, '\n');
        qw_json_indent(out, 2);
        qw_write_link(out, 2, &document->links[i]);
    }
    if (document->link_count > 0) {
        qw_buffer_append_byte(out, '\n');
        qw_json_indent(out, 1);
    }
    qw_buffer_append_byte(out, ']');

    if (document->provenance.reader_id != NULL) {
        qw_buffer_append_byte(out, ',');
        qw_member(out, 1, "provenance");
        qw_write_provenance(out, 1, &document->provenance);
    }

    qw_buffer_append_byte(out, ',');
    qw_member(out, 1, "warnings");
    qw_buffer_append_byte(out, '[');
    for (i = 0; i < document->warning_count; i++) {
        const QwWarning *warning = &document->warnings[i];
        if (i > 0) {
            qw_buffer_append_byte(out, ',');
        }
        qw_buffer_append_byte(out, '\n');
        qw_json_indent(out, 2);
        qw_buffer_append_byte(out, '{');
        qw_member(out, 3, "code");
        qw_json_escape(out, warning->code);
        if (warning->message != NULL) {
            qw_buffer_append_byte(out, ',');
            qw_member(out, 3, "message");
            qw_json_escape(out, warning->message);
        }
        if (warning->location != NULL) {
            qw_buffer_append_byte(out, ',');
            qw_member(out, 3, "location");
            qw_json_escape(out, warning->location);
        }
        qw_close_object(out, 2);
    }
    if (document->warning_count > 0) {
        qw_buffer_append_byte(out, '\n');
        qw_json_indent(out, 1);
    }
    qw_buffer_append_byte(out, ']');

    qw_buffer_append_byte(out, ',');
    qw_member(out, 1, "losses");
    qw_buffer_append_byte(out, '[');
    for (i = 0; i < document->loss_count; i++) {
        const QwLoss *loss = &document->losses[i];
        if (i > 0) {
            qw_buffer_append_byte(out, ',');
        }
        qw_buffer_append_byte(out, '\n');
        qw_json_indent(out, 2);
        qw_buffer_append_byte(out, '{');
        qw_member(out, 3, "feature");
        qw_json_escape(out, qw_feature_name(loss->feature));
        qw_buffer_append_byte(out, ',');
        qw_member(out, 3, "severity");
        qw_json_escape(out, qw_loss_severity_name(loss->severity));
        if (loss->detail != NULL) {
            qw_buffer_append_byte(out, ',');
            qw_member(out, 3, "detail");
            qw_json_escape(out, loss->detail);
        }
        qw_close_object(out, 2);
    }
    if (document->loss_count > 0) {
        qw_buffer_append_byte(out, '\n');
        qw_json_indent(out, 1);
    }
    qw_buffer_append_byte(out, ']');

    qw_buffer_append_cstr(out, "\n}\n");
    return QW_STATUS_OK;
}
