/* Determinism and id stability for Quirewise::Core. */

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

static QwDocument *build_document(const char *source_hash,
                                  const char *options_hash) {
    QwError error;
    QwDocumentBuilder *builder;
    QwSection *section;
    QwBlock *block;
    QwRun *run;
    QwArena *arena;

    qw_error_clear(&error);
    builder = qw_document_builder_create(&error);
    CHECK(builder != NULL);
    arena = qw_document_builder_arena(builder);
    qw_document_builder_set_fingerprint(builder, source_hash, options_hash);
    section = qw_builder_add_flow_section(builder);
    block = qw_flow_section_add_block(section, QW_BLOCK_PARAGRAPH);
    run = qw_block_add_run(block);
    run->text = qw_arena_strdup(arena, "deterministic");
    return qw_document_builder_finish(builder, &error);
}

static int serialize_document(const QwDocument *document, QwBuffer *out) {
    return qw_document_serialize(document, QW_IR_FORMAT_JSON, out);
}

int main(void) {
    QwDocument *a;
    QwDocument *b;
    QwBuffer first;
    QwBuffer second;
    QwDocument *other;

    a = build_document("sha256:aaa", "sha256:opts");
    b = build_document("sha256:aaa", "sha256:opts");
    CHECK(a != NULL && b != NULL);
    CHECK(strcmp(qw_document_id(a), qw_document_id(b)) == 0);

    qw_buffer_init(&first);
    qw_buffer_init(&second);
    CHECK(serialize_document(a, &first) == QW_STATUS_OK);
    CHECK(serialize_document(b, &second) == QW_STATUS_OK);
    CHECK(first.size == second.size);
    CHECK(first.size > 0);
    if (first.size == second.size && first.size > 0) {
        CHECK(memcmp(first.data, second.data, first.size) == 0);
    }

    /* A different source hash must change the id. */
    other = build_document("sha256:bbb", "sha256:opts");
    CHECK(other != NULL);
    CHECK(strcmp(qw_document_id(a), qw_document_id(other)) != 0);
    qw_document_free(a);
    qw_document_free(b);
    qw_document_free(other);
    qw_buffer_free(&first);
    qw_buffer_free(&second);

    if (g_failures != 0) {
        fprintf(stderr, "%d determinism check(s) failed\n", g_failures);
        return 1;
    }
    printf("quirewise_core_determinism: all checks passed\n");
    return 0;
}
