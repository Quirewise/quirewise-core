/*
 * Tests for the private Office ZIP container reader (office_internal.h).
 *
 * Plain C, no fixture files. Stored entries are produced by the small ZIP
 * writer below; the single deflated entry embeds the raw DEFLATE payload, the
 * uncompressed size and the CRC-32 produced at development time with Python:
 *
 *     import zlib
 *     text = b"The quick brown fox jumps over the lazy dog 0123456789\n" * 100
 *     z = zlib.compressobj(9, zlib.DEFLATED, -15)
 *     payload = z.compress(text) + z.flush()
 *     print(len(text), len(payload), hex(zlib.crc32(text) & 0xFFFFFFFF))
 *     # 5500 88 0xedd22b6e
 *
 * Malformed inputs are produced by patching one field of a valid archive, so
 * every failure path sees a byte buffer that is otherwise well formed.
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/zip.h"

static int g_failures;

#define CHECK(condition)                                                        \
    do {                                                                        \
        if (!(condition)) {                                                      \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__,              \
                    #condition);                                                 \
            g_failures++;                                                        \
        }                                                                        \
    } while (0)

static void check_error_impl(const QwError *error, QwStatus status,
                             const char *code, const char *file, int line) {
    if (error->status != status) {
        fprintf(stderr, "FAIL %s:%d: status %d, expected %d\n", file, line,
                (int)error->status, (int)status);
        g_failures++;
        return;
    }
    if (error->category != qw_status_category(status)) {
        fprintf(stderr, "FAIL %s:%d: category %d, expected %d\n", file, line,
                (int)error->category, (int)qw_status_category(status));
        g_failures++;
    }
    if (strcmp(error->code, code) != 0) {
        fprintf(stderr, "FAIL %s:%d: code \"%s\", expected \"%s\"\n", file,
                line, error->code, code);
        g_failures++;
    }
}

#define CHECK_ERROR(error, status, code) \
    check_error_impl((error), (status), (code), __FILE__, __LINE__)

static void check_bytes_impl(const QwBuffer *buffer, const void *expected,
                             size_t expected_size, const char *file, int line) {
    if (buffer->size != expected_size) {
        fprintf(stderr, "FAIL %s:%d: size %lu, expected %lu\n", file, line,
                (unsigned long)buffer->size, (unsigned long)expected_size);
        g_failures++;
        return;
    }
    if (expected_size > 0u && memcmp(buffer->data, expected, expected_size) != 0) {
        fprintf(stderr, "FAIL %s:%d: content mismatch (%lu bytes)\n", file, line,
                (unsigned long)expected_size);
        g_failures++;
    }
}

#define CHECK_BYTES(buffer, expected, expected_size) \
    check_bytes_impl((buffer), (expected), (expected_size), __FILE__, __LINE__)

#define CHECK_TEXT(buffer, text) \
    CHECK_BYTES((buffer), (text), strlen(text))

/* ------------------------------------------------------ ZIP test writer -- */

#define TEST_ZIP_CAPACITY ((size_t)16384u)
#define TEST_ZIP_MAX_ENTRIES ((size_t)8u)
#define TEST_ZIP_NAME_CAPACITY ((size_t)128u)

typedef struct TestZipEntry {
    char name[TEST_ZIP_NAME_CAPACITY];
    uint16_t flags;
    uint16_t method;
    uint32_t crc;
    uint32_t compressed_size;
    uint32_t uncompressed_size;
    size_t local_offset;
    size_t payload_offset;
    size_t central_offset;
} TestZipEntry;

typedef struct TestZip {
    uint8_t data[TEST_ZIP_CAPACITY];
    size_t size;
    size_t eocd_offset;
    size_t central_offset;
    size_t count;
    TestZipEntry entries[TEST_ZIP_MAX_ENTRIES];
} TestZip;

static void test_zip_overflow(void) {
    fprintf(stderr, "FAIL: the in-test ZIP buffer is too small\n");
    exit(1);
}

static void test_zip_put_u16(TestZip *zip, uint16_t value) {
    if (zip->size + 2u > TEST_ZIP_CAPACITY) {
        test_zip_overflow();
    }
    zip->data[zip->size++] = (uint8_t)(value & 0xFFu);
    zip->data[zip->size++] = (uint8_t)((value >> 8) & 0xFFu);
}

static void test_zip_put_u32(TestZip *zip, uint32_t value) {
    if (zip->size + 4u > TEST_ZIP_CAPACITY) {
        test_zip_overflow();
    }
    zip->data[zip->size++] = (uint8_t)(value & 0xFFu);
    zip->data[zip->size++] = (uint8_t)((value >> 8) & 0xFFu);
    zip->data[zip->size++] = (uint8_t)((value >> 16) & 0xFFu);
    zip->data[zip->size++] = (uint8_t)((value >> 24) & 0xFFu);
}

static void test_zip_put_bytes(TestZip *zip, const void *data, size_t size) {
    if (size > TEST_ZIP_CAPACITY - zip->size) {
        test_zip_overflow();
    }
    if (size > 0u) {
        memcpy(zip->data + zip->size, data, size);
        zip->size += size;
    }
}

static void test_zip_patch_u16(TestZip *zip, size_t offset, uint16_t value) {
    if (offset + 2u > zip->size) {
        test_zip_overflow();
    }
    zip->data[offset] = (uint8_t)(value & 0xFFu);
    zip->data[offset + 1u] = (uint8_t)((value >> 8) & 0xFFu);
}

static void test_zip_patch_u32(TestZip *zip, size_t offset, uint32_t value) {
    if (offset + 4u > zip->size) {
        test_zip_overflow();
    }
    zip->data[offset] = (uint8_t)(value & 0xFFu);
    zip->data[offset + 1u] = (uint8_t)((value >> 8) & 0xFFu);
    zip->data[offset + 2u] = (uint8_t)((value >> 16) & 0xFFu);
    zip->data[offset + 3u] = (uint8_t)((value >> 24) & 0xFFu);
}

static void test_zip_start(TestZip *zip) {
    memset(zip, 0, sizeof(*zip));
}

/* Adds one entry. For method 8, payload is the raw DEFLATE stream. */
static void test_zip_add(TestZip *zip, const char *name, uint16_t method,
                         uint16_t flags, const void *payload,
                         size_t payload_size, uint32_t uncompressed_size,
                         uint32_t crc) {
    TestZipEntry *entry;
    size_t name_length;

    if (zip->count >= TEST_ZIP_MAX_ENTRIES) {
        test_zip_overflow();
    }
    name_length = strlen(name);
    if (name_length + 1u > TEST_ZIP_NAME_CAPACITY ||
        name_length > 0xFFFFu || payload_size > 0xFFFFFFFFu) {
        test_zip_overflow();
    }
    entry = &zip->entries[zip->count];
    memset(entry, 0, sizeof(*entry));
    memcpy(entry->name, name, name_length + 1u);
    entry->flags = flags;
    entry->method = method;
    entry->crc = crc;
    entry->compressed_size = (uint32_t)payload_size;
    entry->uncompressed_size = uncompressed_size;
    entry->local_offset = zip->size;

    test_zip_put_u32(zip, 0x04034b50u); /* local file header signature */
    test_zip_put_u16(zip, 20u);         /* version needed to extract */
    test_zip_put_u16(zip, flags);
    test_zip_put_u16(zip, method);
    test_zip_put_u16(zip, 0u);    /* modification time */
    test_zip_put_u16(zip, 0x21u); /* modification date (1980-01-01) */
    test_zip_put_u32(zip, crc);
    test_zip_put_u32(zip, (uint32_t)payload_size);
    test_zip_put_u32(zip, uncompressed_size);
    test_zip_put_u16(zip, (uint16_t)name_length);
    test_zip_put_u16(zip, 0u); /* extra field length */
    test_zip_put_bytes(zip, name, name_length);
    entry->payload_offset = zip->size;
    test_zip_put_bytes(zip, payload, payload_size);
    zip->count++;
}

static void test_zip_finish(TestZip *zip) {
    size_t central_start = zip->size;
    size_t central_size;
    size_t i;

    for (i = 0; i < zip->count; i++) {
        TestZipEntry *entry = &zip->entries[i];
        size_t name_length = strlen(entry->name);

        entry->central_offset = zip->size;
        test_zip_put_u32(zip, 0x02014b50u); /* central directory signature */
        test_zip_put_u16(zip, 20u);         /* version made by */
        test_zip_put_u16(zip, 20u);         /* version needed to extract */
        test_zip_put_u16(zip, entry->flags);
        test_zip_put_u16(zip, entry->method);
        test_zip_put_u16(zip, 0u);
        test_zip_put_u16(zip, 0x21u);
        test_zip_put_u32(zip, entry->crc);
        test_zip_put_u32(zip, entry->compressed_size);
        test_zip_put_u32(zip, entry->uncompressed_size);
        test_zip_put_u16(zip, (uint16_t)name_length);
        test_zip_put_u16(zip, 0u); /* extra field length */
        test_zip_put_u16(zip, 0u); /* comment length */
        test_zip_put_u16(zip, 0u); /* disk number start */
        test_zip_put_u16(zip, 0u); /* internal attributes */
        test_zip_put_u32(zip, 0u); /* external attributes */
        test_zip_put_u32(zip, (uint32_t)entry->local_offset);
        test_zip_put_bytes(zip, entry->name, name_length);
    }
    zip->central_offset = central_start;
    central_size = zip->size - central_start;

    zip->eocd_offset = zip->size;
    test_zip_put_u32(zip, 0x06054b50u); /* end of central directory signature */
    test_zip_put_u16(zip, 0u);          /* number of this disk */
    test_zip_put_u16(zip, 0u);          /* disk with the central directory */
    test_zip_put_u16(zip, (uint16_t)zip->count);
    test_zip_put_u16(zip, (uint16_t)zip->count);
    test_zip_put_u32(zip, (uint32_t)central_size);
    test_zip_put_u32(zip, (uint32_t)central_start);
    test_zip_put_u16(zip, 0u); /* archive comment length */
}

/* Reference CRC-32, deliberately table free: the test data is tiny. */
static uint32_t test_crc32(const uint8_t *data, size_t size) {
    uint32_t crc = 0xFFFFFFFFu;
    size_t i;
    unsigned bit;

    for (i = 0; i < size; i++) {
        crc ^= (uint32_t)data[i];
        for (bit = 0; bit < 8u; bit++) {
            crc = (crc & 1u) != 0u ? (crc >> 1) ^ 0xEDB88320u : crc >> 1;
        }
    }
    return crc ^ 0xFFFFFFFFu;
}

static QwZip *open_zip(QwArena *arena, const TestZip *zip,
                             const QwLimits *limits, QwError *error) {
    return qw_zip_open(arena, zip->data, zip->size, limits, error);
}

/* ---------------------------------------------------------------- data --- */

static const uint8_t k_raw_bytes[] = {0x00u, 0x01u, 0x02u, 0x7Fu, 0x80u, 0xFFu,
                                      0x0Au, 0x0Du, 0xDEu, 0xADu, 0xBEu, 0xEFu};

static const char k_hello[] = "Hello, Quirewise!\n";

/* Raw DEFLATE stream for "The quick brown fox ...0123456789\n" x 100. */
#define DEFLATE_LINE "The quick brown fox jumps over the lazy dog 0123456789\n"
#define DEFLATE_REPEATS 100u
#define DEFLATE_UNCOMPRESSED_SIZE 5500u
#define DEFLATE_COMPRESSED_SIZE 88u
#define DEFLATE_CRC32 0xEDD22B6Eu

static const uint8_t k_deflate_payload[DEFLATE_COMPRESSED_SIZE] = {
    0xed, 0xcb, 0x47, 0x15, 0x80, 0x30, 0x10, 0x40, 0xc1, 0x3b, 0x2a,
    0x56, 0x02, 0xbd, 0xf8, 0xc0, 0x00, 0xbd, 0x13, 0x08, 0x84, 0xa6,
    0x1e, 0x0c, 0xe0, 0xe0, 0x9f, 0xe7, 0x4d, 0xda, 0x56, 0xb2, 0x9a,
    0xae, 0x18, 0x24, 0xd7, 0xea, 0x9c, 0xa5, 0x56, 0x97, 0xf4, 0x66,
    0x5a, 0x36, 0x51, 0x47, 0xa5, 0x65, 0xff, 0x78, 0xcc, 0x9e, 0x5b,
    0x4a, 0xd5, 0x88, 0xed, 0xb8, 0x9e, 0x1f, 0x84, 0x51, 0x9c, 0x58,
    0x29, 0x8d, 0x46, 0xa3, 0xd1, 0x68, 0x34, 0x1a, 0x8d, 0x46, 0xa3,
    0xd1, 0x68, 0x34, 0x1a, 0x8d, 0x46, 0xa3, 0xd1, 0xfe, 0xdb, 0x0b};

static void build_deflate_expected(QwBuffer *expected) {
    unsigned repeat;

    qw_buffer_init(expected);
    for (repeat = 0; repeat < DEFLATE_REPEATS; repeat++) {
        CHECK(qw_buffer_append(expected, DEFLATE_LINE,
                               sizeof(DEFLATE_LINE) - 1u) == QW_STATUS_OK);
    }
}

/* --------------------------------------------------------------- tests --- */

static void test_stored_entries(void) {
    QwArena *arena;
    QwError error;
    TestZip zip;
    QwZip *handle;
    const QwZipEntry *entry;
    const QwZipEntry *raw_entry;
    QwBuffer buffer;
    QwBuffer second;

    arena = qw_arena_create(4096u);
    CHECK(arena != NULL);
    if (arena == NULL) {
        return;
    }
    qw_error_clear(&error);
    qw_buffer_init(&buffer);
    qw_buffer_init(&second);

    test_zip_start(&zip);
    test_zip_add(&zip, "hello.txt", 0u, 0u, k_hello, strlen(k_hello),
                 (uint32_t)strlen(k_hello),
                 test_crc32((const uint8_t *)k_hello, strlen(k_hello)));
    test_zip_add(&zip, "dir/raw.bin", 0u, 0u, k_raw_bytes, sizeof(k_raw_bytes),
                 (uint32_t)sizeof(k_raw_bytes),
                 test_crc32(k_raw_bytes, sizeof(k_raw_bytes)));
    test_zip_finish(&zip);

    handle = open_zip(arena, &zip, NULL, &error);
    CHECK(handle != NULL);
    if (handle != NULL) {
        CHECK(qw_zip_entry_count(handle) == 2u);
        CHECK(qw_zip_entry_at(handle, 2u) == NULL);
        CHECK(qw_zip_entry_at(handle, (size_t)-1) == NULL);
        CHECK(qw_zip_find(handle, "missing.xml") == NULL);
        CHECK(qw_zip_find(handle, "HELLO.TXT") == NULL);

        entry = qw_zip_entry_at(handle, 0u);
        CHECK(entry != NULL);
        if (entry != NULL) {
            CHECK(entry->name != NULL);
            CHECK(entry->name_length == strlen("hello.txt"));
            CHECK(strcmp(entry->name, "hello.txt") == 0);
            CHECK(entry->size == strlen(k_hello));
            CHECK(entry->compressed_size == strlen(k_hello));
            CHECK(entry->method == 0);
            CHECK(entry->flags == 0u);
            CHECK(entry->local_offset == zip.entries[0].local_offset);
            CHECK(qw_zip_find(handle, "hello.txt") == entry);
        }

        CHECK(qw_zip_read(handle, entry, &buffer, &error) ==
              QW_STATUS_OK);
        CHECK(!qw_error_is_set(&error));
        CHECK_TEXT(&buffer, k_hello);

        raw_entry = qw_zip_find(handle, "dir/raw.bin");
        CHECK(raw_entry != NULL);
        if (raw_entry != NULL) {
            CHECK(raw_entry->size == sizeof(k_raw_bytes));
            CHECK(raw_entry->compressed_size == sizeof(k_raw_bytes));
            CHECK(raw_entry->local_offset == zip.entries[1].local_offset);
        }
        /* read appends to the caller's buffer instead of resetting it. */
        CHECK(qw_buffer_append(&second, "P", 1u) == QW_STATUS_OK);
        CHECK(qw_zip_read(handle, raw_entry, &second, &error) ==
              QW_STATUS_OK);
        CHECK(second.size == 1u + sizeof(k_raw_bytes));
        if (second.size == 1u + sizeof(k_raw_bytes)) {
            CHECK(second.data[0] == (uint8_t)'P');
            CHECK(memcmp(second.data + 1u, k_raw_bytes, sizeof(k_raw_bytes)) ==
                  0);
        }
        qw_zip_close(handle);
    }

    qw_buffer_free(&buffer);
    qw_buffer_free(&second);
    qw_arena_destroy(arena);
}

static void test_empty_archive(void) {
    QwArena *arena;
    QwError error;
    TestZip zip;
    QwZip *handle;

    arena = qw_arena_create(4096u);
    CHECK(arena != NULL);
    if (arena == NULL) {
        return;
    }
    qw_error_clear(&error);

    test_zip_start(&zip);
    test_zip_finish(&zip);
    CHECK(zip.size == 22u);

    handle = open_zip(arena, &zip, NULL, &error);
    CHECK(handle != NULL);
    if (handle != NULL) {
        CHECK(qw_zip_entry_count(handle) == 0u);
        CHECK(qw_zip_entry_at(handle, 0u) == NULL);
        CHECK(qw_zip_find(handle, "anything") == NULL);
        CHECK(qw_zip_find(handle, "") == NULL);
        qw_zip_close(handle);
    }
    qw_arena_destroy(arena);
}

static void test_empty_stored_entry(void) {
    QwArena *arena;
    QwError error;
    TestZip zip;
    QwZip *handle;
    const QwZipEntry *entry;
    QwBuffer buffer;

    arena = qw_arena_create(4096u);
    CHECK(arena != NULL);
    if (arena == NULL) {
        return;
    }
    qw_error_clear(&error);
    qw_buffer_init(&buffer);

    test_zip_start(&zip);
    test_zip_add(&zip, "empty.txt", 0u, 0u, NULL, 0u, 0u, 0u);
    test_zip_finish(&zip);

    handle = open_zip(arena, &zip, NULL, &error);
    CHECK(handle != NULL);
    if (handle != NULL) {
        entry = qw_zip_find(handle, "empty.txt");
        CHECK(entry != NULL);
        CHECK(qw_zip_read(handle, entry, &buffer, &error) ==
              QW_STATUS_OK);
        CHECK(buffer.size == 0u);
        qw_zip_close(handle);
    }
    qw_buffer_free(&buffer);
    qw_arena_destroy(arena);
}

static void test_deflated_entry(void) {
    QwArena *arena;
    QwError error;
    TestZip zip;
    QwZip *handle;
    const QwZipEntry *entry;
    QwBuffer expected;
    QwBuffer first;
    QwBuffer second;

    arena = qw_arena_create(4096u);
    CHECK(arena != NULL);
    if (arena == NULL) {
        return;
    }
    qw_error_clear(&error);
    qw_buffer_init(&first);
    qw_buffer_init(&second);
    build_deflate_expected(&expected);
    CHECK(expected.size == DEFLATE_UNCOMPRESSED_SIZE);

    test_zip_start(&zip);
    test_zip_add(&zip, "word/document.xml", 8u, 0u, k_deflate_payload,
                 DEFLATE_COMPRESSED_SIZE, DEFLATE_UNCOMPRESSED_SIZE,
                 DEFLATE_CRC32);
    test_zip_finish(&zip);

    handle = open_zip(arena, &zip, NULL, &error);
    CHECK(handle != NULL);
    if (handle != NULL) {
        entry = qw_zip_find(handle, "word/document.xml");
        CHECK(entry != NULL);
        if (entry != NULL) {
            CHECK(entry->method == 8);
            CHECK(entry->size == DEFLATE_UNCOMPRESSED_SIZE);
            CHECK(entry->compressed_size == DEFLATE_COMPRESSED_SIZE);
        }
        CHECK(qw_zip_read(handle, entry, &first, &error) ==
              QW_STATUS_OK);
        CHECK(!qw_error_is_set(&error));
        CHECK_BYTES(&first, expected.data, expected.size);

        /* Determinism: a second read produces the same bytes. */
        CHECK(qw_zip_read(handle, entry, &second, &error) ==
              QW_STATUS_OK);
        CHECK(first.size == second.size);
        if (first.size == second.size && first.size > 0u) {
            CHECK(memcmp(first.data, second.data, first.size) == 0);
        }
        qw_zip_close(handle);
    }

    qw_buffer_free(&first);
    qw_buffer_free(&second);
    qw_buffer_free(&expected);
    qw_arena_destroy(arena);
}

static void test_utf8_names(void) {
    static const char k_utf8_name[] = "caf\xC3\xA9.xml";
    static const char k_plain_name[] = "na\xC3\xAFve.bin";
    QwArena *arena;
    QwError error;
    TestZip zip;
    QwZip *handle;
    const QwZipEntry *entry;

    arena = qw_arena_create(4096u);
    CHECK(arena != NULL);
    if (arena == NULL) {
        return;
    }
    qw_error_clear(&error);

    test_zip_start(&zip);
    test_zip_add(&zip, k_utf8_name, 0u, 0x0800u, "utf8", 4u, 4u,
                 test_crc32((const uint8_t *)"utf8", 4u));
    test_zip_add(&zip, k_plain_name, 0u, 0u, "plain", 5u, 5u,
                 test_crc32((const uint8_t *)"plain", 5u));
    test_zip_finish(&zip);

    handle = open_zip(arena, &zip, NULL, &error);
    CHECK(handle != NULL);
    if (handle != NULL) {
        entry = qw_zip_find(handle, k_utf8_name);
        CHECK(entry != NULL);
        if (entry != NULL) {
            CHECK(entry->name_length == strlen(k_utf8_name));
            CHECK(memcmp(entry->name, k_utf8_name, entry->name_length) == 0);
            CHECK((entry->flags & 0x0800u) != 0u);
        }
        /* Names without the UTF-8 flag are copied byte for byte. */
        entry = qw_zip_find(handle, k_plain_name);
        CHECK(entry != NULL);
        if (entry != NULL) {
            CHECK(memcmp(entry->name, k_plain_name, entry->name_length) == 0);
        }
        qw_zip_close(handle);
    }
    qw_arena_destroy(arena);
}

static void test_duplicate_names(void) {
    QwArena *arena;
    QwError error;
    TestZip zip;
    QwZip *handle;
    const QwZipEntry *entry;
    QwBuffer buffer;

    arena = qw_arena_create(4096u);
    CHECK(arena != NULL);
    if (arena == NULL) {
        return;
    }
    qw_error_clear(&error);
    qw_buffer_init(&buffer);

    test_zip_start(&zip);
    test_zip_add(&zip, "dup.txt", 0u, 0u, "first", 5u, 5u,
                 test_crc32((const uint8_t *)"first", 5u));
    test_zip_add(&zip, "dup.txt", 0u, 0u, "second", 6u, 6u,
                 test_crc32((const uint8_t *)"second", 6u));
    test_zip_finish(&zip);

    handle = open_zip(arena, &zip, NULL, &error);
    CHECK(handle != NULL);
    if (handle != NULL) {
        CHECK(qw_zip_entry_count(handle) == 2u);
        entry = qw_zip_find(handle, "dup.txt");
        CHECK(entry == qw_zip_entry_at(handle, 0u));
        CHECK(qw_zip_read(handle, entry, &buffer, &error) ==
              QW_STATUS_OK);
        CHECK_TEXT(&buffer, "first");
        qw_zip_close(handle);
    }
    qw_buffer_free(&buffer);
    qw_arena_destroy(arena);
}

static void test_bad_directory(void) {
    QwArena *arena;
    QwError error;
    TestZip zip;
    QwZip *handle;

    arena = qw_arena_create(4096u);
    CHECK(arena != NULL);
    if (arena == NULL) {
        return;
    }

    /* Bad central directory record signature. */
    test_zip_start(&zip);
    test_zip_add(&zip, "a.txt", 0u, 0u, "abc", 3u, 3u,
                 test_crc32((const uint8_t *)"abc", 3u));
    test_zip_finish(&zip);
    test_zip_patch_u32(&zip, zip.central_offset, 0x02014b51u);
    qw_error_clear(&error);
    handle = open_zip(arena, &zip, NULL, &error);
    CHECK(handle == NULL);
    CHECK_ERROR(&error, QW_STATUS_ERR_FORMAT, "office/zip_directory");

    /* Central directory declares more bytes than the archive holds. */
    test_zip_start(&zip);
    test_zip_add(&zip, "a.txt", 0u, 0u, "abc", 3u, 3u,
                 test_crc32((const uint8_t *)"abc", 3u));
    test_zip_finish(&zip);
    test_zip_patch_u32(&zip, zip.eocd_offset + 12u,
                       (uint32_t)(zip.eocd_offset - zip.central_offset + 1u));
    qw_error_clear(&error);
    handle = open_zip(arena, &zip, NULL, &error);
    CHECK(handle == NULL);
    CHECK_ERROR(&error, QW_STATUS_ERR_FORMAT, "office/zip_directory");

    /* Truncated central directory record. */
    test_zip_start(&zip);
    test_zip_add(&zip, "a.txt", 0u, 0u, "abc", 3u, 3u,
                 test_crc32((const uint8_t *)"abc", 3u));
    test_zip_finish(&zip);
    test_zip_patch_u32(&zip, zip.eocd_offset + 12u,
                       (uint32_t)(zip.eocd_offset - zip.central_offset - 1u));
    qw_error_clear(&error);
    handle = open_zip(arena, &zip, NULL, &error);
    CHECK(handle == NULL);
    CHECK_ERROR(&error, QW_STATUS_ERR_FORMAT, "office/zip_directory");

    qw_arena_destroy(arena);
}

static void test_truncated_input(void) {
    QwArena *arena;
    QwError error;
    TestZip zip;
    QwZip *handle;
    uint8_t tiny[8];

    arena = qw_arena_create(4096u);
    CHECK(arena != NULL);
    if (arena == NULL) {
        return;
    }
    memset(tiny, 0, sizeof(tiny));

    qw_error_clear(&error);
    handle = qw_zip_open(arena, tiny, sizeof(tiny), NULL, &error);
    CHECK(handle == NULL);
    CHECK_ERROR(&error, QW_STATUS_ERR_FORMAT, "office/zip_truncated");

    qw_error_clear(&error);
    handle = qw_zip_open(arena, tiny, 0u, NULL, &error);
    CHECK(handle == NULL);
    CHECK_ERROR(&error, QW_STATUS_ERR_FORMAT, "office/zip_truncated");

    /* A valid archive with the EOCD cut off cannot be opened. */
    test_zip_start(&zip);
    test_zip_add(&zip, "a.txt", 0u, 0u, "abc", 3u, 3u,
                 test_crc32((const uint8_t *)"abc", 3u));
    test_zip_finish(&zip);
    qw_error_clear(&error);
    handle = qw_zip_open(arena, zip.data, zip.size - 4u, NULL, &error);
    CHECK(handle == NULL);
    CHECK_ERROR(&error, QW_STATUS_ERR_FORMAT, "office/zip_truncated");

    qw_arena_destroy(arena);
}

static void test_truncated_entry_data(void) {
    QwArena *arena;
    QwError error;
    TestZip zip;
    QwZip *handle;
    const QwZipEntry *entry;
    QwBuffer buffer;

    arena = qw_arena_create(4096u);
    CHECK(arena != NULL);
    if (arena == NULL) {
        return;
    }
    qw_error_clear(&error);
    qw_buffer_init(&buffer);

    test_zip_start(&zip);
    test_zip_add(&zip, "a.txt", 0u, 0u, "abc", 3u, 3u,
                 test_crc32((const uint8_t *)"abc", 3u));
    test_zip_finish(&zip);
    /* The local header claims a name far longer than the archive. */
    test_zip_patch_u16(&zip, zip.entries[0].local_offset + 26u, 0xFFFFu);

    handle = open_zip(arena, &zip, NULL, &error);
    CHECK(handle != NULL);
    if (handle != NULL) {
        entry = qw_zip_entry_at(handle, 0u);
        CHECK(entry != NULL);
        CHECK(qw_zip_read(handle, entry, &buffer, &error) ==
              QW_STATUS_ERR_FORMAT);
        CHECK_ERROR(&error, QW_STATUS_ERR_FORMAT, "office/zip_truncated");
        CHECK(buffer.size == 0u);
        qw_zip_close(handle);
    }
    qw_buffer_free(&buffer);
    qw_arena_destroy(arena);
}

static void test_bad_local_signature(void) {
    QwArena *arena;
    QwError error;
    TestZip zip;
    QwZip *handle;
    const QwZipEntry *entry;
    QwBuffer buffer;

    arena = qw_arena_create(4096u);
    CHECK(arena != NULL);
    if (arena == NULL) {
        return;
    }
    qw_error_clear(&error);
    qw_buffer_init(&buffer);

    test_zip_start(&zip);
    test_zip_add(&zip, "a.txt", 0u, 0u, "abc", 3u, 3u,
                 test_crc32((const uint8_t *)"abc", 3u));
    test_zip_finish(&zip);
    test_zip_patch_u32(&zip, zip.entries[0].local_offset, 0x04034b51u);

    handle = open_zip(arena, &zip, NULL, &error);
    CHECK(handle != NULL);
    if (handle != NULL) {
        entry = qw_zip_entry_at(handle, 0u);
        CHECK(qw_zip_read(handle, entry, &buffer, &error) ==
              QW_STATUS_ERR_FORMAT);
        CHECK_ERROR(&error, QW_STATUS_ERR_FORMAT, "office/zip_corrupt");
        CHECK(buffer.size == 0u);
        qw_zip_close(handle);
    }
    qw_buffer_free(&buffer);
    qw_arena_destroy(arena);
}

static void test_crc_mismatch(void) {
    QwArena *arena;
    QwError error;
    TestZip zip;
    QwZip *handle;
    const QwZipEntry *entry;
    QwBuffer buffer;

    arena = qw_arena_create(4096u);
    CHECK(arena != NULL);
    if (arena == NULL) {
        return;
    }
    qw_error_clear(&error);
    qw_buffer_init(&buffer);

    test_zip_start(&zip);
    test_zip_add(&zip, "a.txt", 0u, 0u, "abc", 3u, 3u,
                 test_crc32((const uint8_t *)"abc", 3u));
    test_zip_finish(&zip);
    /* Flip one payload byte but keep the declared CRC. */
    zip.data[zip.entries[0].payload_offset] ^= 0xFFu;

    handle = open_zip(arena, &zip, NULL, &error);
    CHECK(handle != NULL);
    if (handle != NULL) {
        entry = qw_zip_entry_at(handle, 0u);
        CHECK(qw_zip_read(handle, entry, &buffer, &error) ==
              QW_STATUS_ERR_FORMAT);
        CHECK_ERROR(&error, QW_STATUS_ERR_FORMAT, "office/zip_crc");
        CHECK(buffer.size == 0u);
        qw_zip_close(handle);
    }
    qw_buffer_free(&buffer);
    qw_arena_destroy(arena);
}

static void test_encrypted(void) {
    QwArena *arena;
    QwError error;
    TestZip zip;
    QwZip *handle;
    const QwZipEntry *entry;
    QwBuffer buffer;

    arena = qw_arena_create(4096u);
    CHECK(arena != NULL);
    if (arena == NULL) {
        return;
    }
    qw_error_clear(&error);
    qw_buffer_init(&buffer);

    /* Encrypted flag in the central directory record. */
    test_zip_start(&zip);
    test_zip_add(&zip, "secret.bin", 0u, 0x0001u, "data", 4u, 4u,
                 test_crc32((const uint8_t *)"data", 4u));
    test_zip_finish(&zip);
    handle = open_zip(arena, &zip, NULL, &error);
    if (handle != NULL) {
        entry = qw_zip_entry_at(handle, 0u);
        CHECK(qw_zip_read(handle, entry, &buffer, &error) ==
              QW_STATUS_ERR_SECURITY);
        CHECK_ERROR(&error, QW_STATUS_ERR_SECURITY, "office/zip_encrypted");
        CHECK(buffer.size == 0u);
        qw_zip_close(handle);
    } else {
        /* Rejecting at open is also acceptable as long as it is SECURITY. */
        CHECK_ERROR(&error, QW_STATUS_ERR_SECURITY, "office/zip_encrypted");
    }

    /* Encrypted flag only in the local file header. */
    test_zip_start(&zip);
    test_zip_add(&zip, "secret.bin", 0u, 0u, "data", 4u, 4u,
                 test_crc32((const uint8_t *)"data", 4u));
    test_zip_finish(&zip);
    test_zip_patch_u16(&zip, zip.entries[0].local_offset + 6u, 0x0001u);
    handle = open_zip(arena, &zip, NULL, &error);
    if (handle != NULL) {
        entry = qw_zip_entry_at(handle, 0u);
        CHECK(qw_zip_read(handle, entry, &buffer, &error) ==
              QW_STATUS_ERR_SECURITY);
        CHECK_ERROR(&error, QW_STATUS_ERR_SECURITY, "office/zip_encrypted");
        qw_zip_close(handle);
    } else {
        CHECK_ERROR(&error, QW_STATUS_ERR_SECURITY, "office/zip_encrypted");
    }

    qw_buffer_free(&buffer);
    qw_arena_destroy(arena);
}

static void test_unsupported_method(void) {
    QwArena *arena;
    QwError error;
    TestZip zip;
    QwZip *handle;
    const QwZipEntry *entry;
    QwBuffer buffer;

    arena = qw_arena_create(4096u);
    CHECK(arena != NULL);
    if (arena == NULL) {
        return;
    }
    qw_error_clear(&error);
    qw_buffer_init(&buffer);

    test_zip_start(&zip);
    test_zip_add(&zip, "method12.bin", 12u, 0u, "abcd", 4u, 4u,
                 test_crc32((const uint8_t *)"abcd", 4u));
    test_zip_finish(&zip);

    handle = open_zip(arena, &zip, NULL, &error);
    if (handle != NULL) {
        entry = qw_zip_entry_at(handle, 0u);
        CHECK(qw_zip_read(handle, entry, &buffer, &error) ==
              QW_STATUS_ERR_UNSUPPORTED);
        CHECK_ERROR(&error, QW_STATUS_ERR_UNSUPPORTED, "office/zip_method");
        CHECK(buffer.size == 0u);
        qw_zip_close(handle);
    } else {
        CHECK_ERROR(&error, QW_STATUS_ERR_UNSUPPORTED, "office/zip_method");
    }
    qw_buffer_free(&buffer);
    qw_arena_destroy(arena);
}

static void test_zip64(void) {
    QwArena *arena;
    QwError error;
    TestZip zip;
    QwZip *handle;
    uint8_t with_locator[64];
    size_t locator_size = 20u;

    arena = qw_arena_create(4096u);
    CHECK(arena != NULL);
    if (arena == NULL) {
        return;
    }

    /* Sentinel entry count in the classic EOCD. */
    test_zip_start(&zip);
    test_zip_finish(&zip);
    test_zip_patch_u16(&zip, zip.eocd_offset + 10u, 0xFFFFu);
    qw_error_clear(&error);
    handle = open_zip(arena, &zip, NULL, &error);
    CHECK(handle == NULL);
    CHECK_ERROR(&error, QW_STATUS_ERR_UNSUPPORTED, "office/zip64");

    /* Sentinel central directory offset. */
    test_zip_start(&zip);
    test_zip_finish(&zip);
    test_zip_patch_u32(&zip, zip.eocd_offset + 16u, 0xFFFFFFFFu);
    qw_error_clear(&error);
    handle = open_zip(arena, &zip, NULL, &error);
    CHECK(handle == NULL);
    CHECK_ERROR(&error, QW_STATUS_ERR_UNSUPPORTED, "office/zip64");

    /* ZIP64 EOCD locator immediately before the classic EOCD. */
    test_zip_start(&zip);
    test_zip_finish(&zip);
    memset(with_locator, 0, sizeof(with_locator));
    with_locator[0] = 0x50u; /* PK\x06\x07 */
    with_locator[1] = 0x4Bu;
    with_locator[2] = 0x06u;
    with_locator[3] = 0x07u;
    if (locator_size + zip.size <= sizeof(with_locator)) {
        memcpy(with_locator + locator_size, zip.data, zip.size);
        qw_error_clear(&error);
        handle = qw_zip_open(arena, with_locator,
                                    locator_size + zip.size, NULL, &error);
        CHECK(handle == NULL);
        CHECK_ERROR(&error, QW_STATUS_ERR_UNSUPPORTED, "office/zip64");
    } else {
        CHECK(0);
    }

    qw_arena_destroy(arena);
}

static void test_multidisk(void) {
    QwArena *arena;
    QwError error;
    TestZip zip;
    QwZip *handle;

    arena = qw_arena_create(4096u);
    CHECK(arena != NULL);
    if (arena == NULL) {
        return;
    }

    test_zip_start(&zip);
    test_zip_finish(&zip);
    test_zip_patch_u16(&zip, zip.eocd_offset + 4u, 1u);
    qw_error_clear(&error);
    handle = open_zip(arena, &zip, NULL, &error);
    CHECK(handle == NULL);
    CHECK_ERROR(&error, QW_STATUS_ERR_FORMAT, "office/zip_multidisk");

    test_zip_start(&zip);
    test_zip_finish(&zip);
    test_zip_patch_u16(&zip, zip.eocd_offset + 6u, 1u);
    qw_error_clear(&error);
    handle = open_zip(arena, &zip, NULL, &error);
    CHECK(handle == NULL);
    CHECK_ERROR(&error, QW_STATUS_ERR_FORMAT, "office/zip_multidisk");

    qw_arena_destroy(arena);
}

static void test_budget(void) {
    QwArena *arena;
    QwError error;
    QwLimits limits;
    TestZip zip;
    QwZip *handle;
    uint8_t nine[9];
    uint8_t other_nine[9];

    arena = qw_arena_create(4096u);
    CHECK(arena != NULL);
    if (arena == NULL) {
        return;
    }
    memset(nine, 0x41, sizeof(nine));
    memset(other_nine, 0x42, sizeof(other_nine));

    /* 18 uncompressed bytes against a 16 byte memory limit. */
    qw_limits_init(&limits);
    limits.max_memory = 16u;
    test_zip_start(&zip);
    test_zip_add(&zip, "a.bin", 0u, 0u, nine, sizeof(nine),
                 (uint32_t)sizeof(nine), test_crc32(nine, sizeof(nine)));
    test_zip_add(&zip, "b.bin", 0u, 0u, other_nine, sizeof(other_nine),
                 (uint32_t)sizeof(other_nine),
                 test_crc32(other_nine, sizeof(other_nine)));
    test_zip_finish(&zip);
    qw_error_clear(&error);
    handle = open_zip(arena, &zip, &limits, &error);
    CHECK(handle == NULL);
    CHECK_ERROR(&error, QW_STATUS_ERR_RESOURCE_LIMIT, "office/zip_budget");

    /* More than 4096 entries: reject from the EOCD count alone. */
    test_zip_start(&zip);
    test_zip_finish(&zip);
    test_zip_patch_u16(&zip, zip.eocd_offset + 8u, 4097u);
    test_zip_patch_u16(&zip, zip.eocd_offset + 10u, 4097u);
    qw_error_clear(&error);
    handle = open_zip(arena, &zip, NULL, &error);
    CHECK(handle == NULL);
    CHECK_ERROR(&error, QW_STATUS_ERR_RESOURCE_LIMIT, "office/zip_budget");

    qw_arena_destroy(arena);
}

static void test_invalid_arguments(void) {
    QwArena *arena;
    QwError error;
    QwBuffer buffer;
    uint8_t byte = 0u;

    arena = qw_arena_create(4096u);
    CHECK(arena != NULL);
    if (arena == NULL) {
        return;
    }
    qw_buffer_init(&buffer);

    qw_error_clear(&error);
    CHECK(qw_zip_open(NULL, &byte, 1u, NULL, &error) == NULL);
    CHECK_ERROR(&error, QW_STATUS_ERR_INVALID_ARGUMENT, "office/zip_argument");

    qw_error_clear(&error);
    CHECK(qw_zip_open(arena, NULL, 0u, NULL, &error) == NULL);
    CHECK_ERROR(&error, QW_STATUS_ERR_INVALID_ARGUMENT, "office/zip_argument");

    CHECK(qw_zip_entry_count(NULL) == 0u);
    CHECK(qw_zip_entry_at(NULL, 0u) == NULL);
    CHECK(qw_zip_find(NULL, "x") == NULL);

    qw_error_clear(&error);
    CHECK(qw_zip_read(NULL, NULL, &buffer, &error) ==
          QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK_ERROR(&error, QW_STATUS_ERR_INVALID_ARGUMENT, "office/zip_argument");

    qw_zip_close(NULL);

    qw_buffer_free(&buffer);
    qw_arena_destroy(arena);
}

static void test_mutation_robustness(void) {
    QwArena *arena;
    QwError error;
    QwLimits limits;
    TestZip base;
    size_t i;

    arena = qw_arena_create(4096u);
    CHECK(arena != NULL);
    if (arena == NULL) {
        return;
    }
    /* Keep mutated budgets bounded so a corruption cannot ask for much. */
    qw_limits_init(&limits);
    limits.max_memory = (uint64_t)1u << 20;

    test_zip_start(&base);
    test_zip_add(&base, "one.txt", 0u, 0u, "content one", 11u, 11u,
                 test_crc32((const uint8_t *)"content one", 11u));
    test_zip_add(&base, "two.bin", 0u, 0u, k_raw_bytes, sizeof(k_raw_bytes),
                 (uint32_t)sizeof(k_raw_bytes),
                 test_crc32(k_raw_bytes, sizeof(k_raw_bytes)));
    test_zip_finish(&base);

    /* Single-byte corruption at every position must never crash. */
    for (i = 0; i < base.size; i++) {
        TestZip mutated = base;
        QwZip *handle;
        size_t index;

        mutated.data[i] ^= 0xA5u;
        qw_error_clear(&error);
        handle = open_zip(arena, &mutated, &limits, &error);
        if (handle == NULL) {
            CHECK(qw_error_is_set(&error));
            continue;
        }
        CHECK(!qw_error_is_set(&error));
        for (index = 0; index < qw_zip_entry_count(handle); index++) {
            const QwZipEntry *entry =
                qw_zip_entry_at(handle, index);
            QwBuffer out;
            int status;

            qw_buffer_init(&out);
            status = qw_zip_read(handle, entry, &out, &error);
            if (status != QW_STATUS_OK) {
                CHECK(qw_error_is_set(&error));
            }
            qw_buffer_free(&out);
        }
        qw_zip_close(handle);
    }

    /* Truncation at every length must be rejected or parsed safely. */
    for (i = 0; i < base.size; i++) {
        QwZip *handle;

        qw_error_clear(&error);
        handle = qw_zip_open(arena, base.data, i, &limits, &error);
        if (handle != NULL) {
            qw_zip_close(handle);
        } else {
            CHECK(qw_error_is_set(&error));
        }
    }

    qw_arena_destroy(arena);
}

int main(void) {
    test_stored_entries();
    test_empty_archive();
    test_empty_stored_entry();
    test_deflated_entry();
    test_utf8_names();
    test_duplicate_names();
    test_bad_directory();
    test_truncated_input();
    test_truncated_entry_data();
    test_bad_local_signature();
    test_crc_mismatch();
    test_encrypted();
    test_unsupported_method();
    test_zip64();
    test_multidisk();
    test_budget();
    test_invalid_arguments();
    test_mutation_robustness();

    if (g_failures != 0) {
        fprintf(stderr, "%d ZIP test failure(s)\n", g_failures);
        return 1;
    }
    printf("core zip tests passed\n");
    return 0;
}
