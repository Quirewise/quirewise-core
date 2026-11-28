/* DEFLATE / zlib decoder tests.
 *
 * Every compressed vector below was generated at development time with
 * Python's zlib module and is embedded so the test needs no files. The
 * hand-built dynamic-Huffman vector is a valid RFC 1951 stream that
 * zlib.decompress() accepts; zlib itself prefers a fixed tree for payloads
 * this small.
 */

#include <stdio.h>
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

/* ------------------------------------------------------------- vectors ---- */

/* zlib.compress(b"Quirewise stored block payload. " * 4, 0) */
static const uint8_t k_stored[139] = {
    0x78, 0x01, 0x01, 0x80, 0x00, 0x7f, 0xff, 0x51, 0x75, 0x69, 0x72, 0x65,
    0x77, 0x69, 0x73, 0x65, 0x20, 0x73, 0x74, 0x6f, 0x72, 0x65, 0x64, 0x20,
    0x62, 0x6c, 0x6f, 0x63, 0x6b, 0x20, 0x70, 0x61, 0x79, 0x6c, 0x6f, 0x61,
    0x64, 0x2e, 0x20, 0x51, 0x75, 0x69, 0x72, 0x65, 0x77, 0x69, 0x73, 0x65,
    0x20, 0x73, 0x74, 0x6f, 0x72, 0x65, 0x64, 0x20, 0x62, 0x6c, 0x6f, 0x63,
    0x6b, 0x20, 0x70, 0x61, 0x79, 0x6c, 0x6f, 0x61, 0x64, 0x2e, 0x20, 0x51,
    0x75, 0x69, 0x72, 0x65, 0x77, 0x69, 0x73, 0x65, 0x20, 0x73, 0x74, 0x6f,
    0x72, 0x65, 0x64, 0x20, 0x62, 0x6c, 0x6f, 0x63, 0x6b, 0x20, 0x70, 0x61,
    0x79, 0x6c, 0x6f, 0x61, 0x64, 0x2e, 0x20, 0x51, 0x75, 0x69, 0x72, 0x65,
    0x77, 0x69, 0x73, 0x65, 0x20, 0x73, 0x74, 0x6f, 0x72, 0x65, 0x64, 0x20,
    0x62, 0x6c, 0x6f, 0x63, 0x6b, 0x20, 0x70, 0x61, 0x79, 0x6c, 0x6f, 0x61,
    0x64, 0x2e, 0x20, 0x2c, 0xe0, 0x2f, 0xc9,
};

/* zlib.compress(b"hello hello hello") - fixed Huffman tree. */
static const uint8_t k_fixed_hello[16] = {
    0x78, 0x9c, 0xcb, 0x48, 0xcd, 0xc9, 0xc9, 0x57, 0xc8, 0x40, 0x90, 0x00,
    0x3a, 0x2e, 0x06, 0x7d,
};

/* Hand-built dynamic-Huffman zlib stream for b"hello hello hello". */
static const uint8_t k_dynamic_hello[29] = {
    0x78, 0x9c, 0x05, 0x80, 0xb1, 0x09, 0x00, 0x00, 0x00, 0x82, 0x5e, 0xe9,
    0x39, 0xc1, 0x21, 0xe8, 0xff, 0x2d, 0xa4, 0x5d, 0xa4, 0x5d, 0xa4, 0xdd,
    0x01, 0x3a, 0x2e, 0x06, 0x7d,
};

/* zlib.compress(b"abcdefghij" * 10240, 9) - 100 KiB of output. */
static const uint8_t k_repeat[232] = {
    0x78, 0xda, 0xed, 0xc6, 0x59, 0x15, 0x00, 0x20, 0x08, 0x00, 0xb0, 0xac,
    0x78, 0x20, 0xda, 0x3f, 0x80, 0x3d, 0x78, 0xdb, 0xd7, 0x62, 0xcc, 0xb5,
    0xf3, 0xd4, 0x7d, 0x61, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0xd6, 0x7a, 0x1f,
    0xee, 0x1a, 0xa1, 0x43,
};

/* compressobj(wbits=-15) over b"The quick brown fox ... " * 5. */
static const uint8_t k_raw_quick[49] = {
    0x0b, 0xc9, 0x48, 0x55, 0x28, 0x2c, 0xcd, 0x4c, 0xce, 0x56, 0x48, 0x2a,
    0xca, 0x2f, 0xcf, 0x53, 0x48, 0xcb, 0xaf, 0x50, 0xc8, 0x2a, 0xcd, 0x2d,
    0x28, 0x56, 0xc8, 0x2f, 0x4b, 0x2d, 0x52, 0x28, 0x01, 0x4a, 0xe7, 0x24,
    0x56, 0x55, 0x2a, 0xa4, 0xe4, 0xa7, 0xeb, 0x29, 0x84, 0x0c, 0x41, 0xc5,
    0x00,
};

/* zlib.compress(b"") */
static const uint8_t k_empty_zlib[8] = {
    0x78, 0x9c, 0x03, 0x00, 0x00, 0x00, 0x00, 0x01,
};

/* compressobj(wbits=-15) over b"" */
static const uint8_t k_empty_raw[2] = {
    0x03, 0x00,
};

/* Two blocks: Z_SYNC_FLUSH after "first block ", then "second block". */
static const uint8_t k_multiblock[33] = {
    0x78, 0xda, 0x4a, 0xcb, 0x2c, 0x2a, 0x2e, 0x51, 0x48, 0xca, 0xc9, 0x4f,
    0xce, 0x56, 0x00, 0x00, 0x00, 0x00, 0xff, 0xff, 0x2b, 0x4e, 0x4d, 0xce,
    0xcf, 0x4b, 0x81, 0x70, 0x00, 0x72, 0x8d, 0x09, 0x1b,
};

/* The 100 KiB vector above drops its last 10 bytes. */
static const uint8_t k_truncated[222] = {
    0x78, 0xda, 0xed, 0xc6, 0x59, 0x15, 0x00, 0x20, 0x08, 0x00, 0xb0, 0xac,
    0x78, 0x20, 0xda, 0x3f, 0x80, 0x3d, 0x78, 0xdb, 0xd7, 0x62, 0xcc, 0xb5,
    0xf3, 0xd4, 0x7d, 0x61, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
    0x66, 0x66, 0x66, 0x66, 0x66, 0x66,
};

/* Stored-block vector with one payload byte flipped. */
static const uint8_t k_stored_corrupt[139] = {
    0x78, 0x01, 0x01, 0x80, 0x00, 0x7f, 0xff, 0x51, 0x75, 0x69, 0x72, 0x65,
    0x77, 0x69, 0x73, 0x65, 0x20, 0x73, 0x74, 0x6f, 0x72, 0x65, 0x64, 0x20,
    0x62, 0x6c, 0x6f, 0x63, 0x6b, 0x20, 0x70, 0x61, 0x79, 0x6c, 0x6f, 0x61,
    0x64, 0x2e, 0x20, 0x51, 0x75, 0x69, 0x72, 0x65, 0x77, 0x69, 0x73, 0x65,
    0x20, 0x73, 0x74, 0x6f, 0x72, 0x65, 0x64, 0x20, 0x62, 0x6c, 0x6f, 0x63,
    0x6b, 0x20, 0x70, 0x61, 0x79, 0x6c, 0x6f, 0x61, 0x64, 0xd1, 0x20, 0x51,
    0x75, 0x69, 0x72, 0x65, 0x77, 0x69, 0x73, 0x65, 0x20, 0x73, 0x74, 0x6f,
    0x72, 0x65, 0x64, 0x20, 0x62, 0x6c, 0x6f, 0x63, 0x6b, 0x20, 0x70, 0x61,
    0x79, 0x6c, 0x6f, 0x61, 0x64, 0x2e, 0x20, 0x51, 0x75, 0x69, 0x72, 0x65,
    0x77, 0x69, 0x73, 0x65, 0x20, 0x73, 0x74, 0x6f, 0x72, 0x65, 0x64, 0x20,
    0x62, 0x6c, 0x6f, 0x63, 0x6b, 0x20, 0x70, 0x61, 0x79, 0x6c, 0x6f, 0x61,
    0x64, 0x2e, 0x20, 0x2c, 0xe0, 0x2f, 0xc9,
};

/* zlib.compress(b"hello hello hello") with the Adler-32 trailer flipped. */
static const uint8_t k_bad_adler[16] = {
    0x78, 0x9c, 0xcb, 0x48, 0xcd, 0xc9, 0xc9, 0x57, 0xc8, 0x40, 0x90, 0x00,
    0x3a, 0x2e, 0x06, 0x82,
};

/* zlib.compress(b"budget payload " * 800) - 12000 bytes of output. */
static const uint8_t k_budget[64] = {
    0x78, 0xda, 0xed, 0xc7, 0xb1, 0x0d, 0x00, 0x10, 0x10, 0x00, 0xc0, 0x55,
    0x7e, 0x35, 0x1f, 0xa2, 0x91, 0x50, 0x50, 0xd8, 0xde, 0x18, 0x9a, 0xbb,
    0xee, 0xf2, 0xd4, 0xde, 0x76, 0xac, 0x72, 0xc7, 0x2c, 0x35, 0x52, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
    0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0xf5, 0x47, 0x1f,
    0xb3, 0x8f, 0xa4, 0xa0,
};

/* 32 pseudo-random bytes (seed 42) that are not a valid stream. */
static const uint8_t k_random[32] = {
    0x39, 0x0c, 0x8c, 0x7d, 0x72, 0x47, 0x34, 0x2c, 0xd8, 0x10, 0x0f, 0x2f,
    0x6f, 0x77, 0x0d, 0x65, 0xd6, 0x70, 0xe5, 0x8e, 0x03, 0x51, 0xd8, 0xae,
    0x8e, 0x4f, 0x6e, 0xac, 0x34, 0x2f, 0xc2, 0x31,
};

/* zlib stream with a preset dictionary (FDICT set), rejected as unsupported. */
static const uint8_t k_dictionary[19] = {
    0x78, 0xf9, 0x56, 0x3b, 0x08, 0x35, 0xcb, 0x48, 0xcd, 0xc9, 0xc9, 0x57,
    0x40, 0x22, 0x01, 0x3a, 0x2e, 0x06, 0x7d,
};

/* BFINAL=1, BTYPE=11 - a reserved block type. */
static const uint8_t k_reserved_block[4] = {
    0x07, 0x00, 0x00, 0x00,
};

/* ------------------------------------------------------------ expected ---- */

#define QW_TEST_REPEAT_SIZE 102400u
static uint8_t k_repeat_expected[QW_TEST_REPEAT_SIZE];

static const char k_stored_payload[] =
    "Quirewise stored block payload. Quirewise stored block payload. "
    "Quirewise stored block payload. Quirewise stored block payload. ";

static const char k_hello[] = "hello hello hello";

static const char k_multiblock_payload[] = "first block second block";

static const char k_quick_payload[] =
    "The quick brown fox jumps over the lazy dog. "
    "The quick brown fox jumps over the lazy dog. "
    "The quick brown fox jumps over the lazy dog. "
    "The quick brown fox jumps over the lazy dog. "
    "The quick brown fox jumps over the lazy dog. ";

static void fill_repeat_expected(void) {
    static const char pattern[] = "abcdefghij";
    size_t i;
    for (i = 0; i < QW_TEST_REPEAT_SIZE; i++) {
        k_repeat_expected[i] = (uint8_t)pattern[i % 10u];
    }
}

/* ------------------------------------------------------------- helpers ---- */

static void check_error(const QwError *error, int status, const char *code) {
    CHECK(error->status == (QwStatus)status);
    CHECK(strcmp(error->code, code) == 0);
    CHECK(error->category == qw_status_category((QwStatus)status));
    CHECK(error->message[0] != '\0');
}

static void check_inflate(const char *label, const uint8_t *input,
                          size_t input_size, size_t max_output,
                          const void *expected, size_t expected_size,
                          int status, const char *code) {
    QwBuffer out;
    QwError error;
    int result;

    qw_buffer_init(&out);
    qw_error_clear(&error);
    result = qw_inflate(input, input_size, max_output, &out, &error);
    if (result != status) {
        fprintf(stderr, "FAIL %s: status %d, expected %d\n", label, result,
                status);
        g_failures++;
    }
    if (result == QW_STATUS_OK) {
        CHECK(out.size == expected_size);
        if (expected_size > 0u && expected != NULL) {
            CHECK(out.data != NULL);
            if (out.data != NULL) {
                CHECK(memcmp(out.data, expected, expected_size) == 0);
            }
        }
        CHECK(error.status == QW_STATUS_OK);
    } else {
        check_error(&error, status, code);
        CHECK(out.size <= out.capacity);
        if (out.size > 0u) {
            CHECK(out.data != NULL);
        }
    }
    qw_buffer_free(&out);
}

/* -------------------------------------------------------------- checks ---- */

static void check_stored_block(void) {
    check_inflate("stored", k_stored, sizeof(k_stored), 0, k_stored_payload,
                  sizeof(k_stored_payload) - 1u, QW_STATUS_OK, NULL);
}

static void check_fixed_huffman(void) {
    check_inflate("fixed", k_fixed_hello, sizeof(k_fixed_hello), 0, k_hello,
                  sizeof(k_hello) - 1u, QW_STATUS_OK, NULL);
}

static void check_dynamic_huffman(void) {
    check_inflate("dynamic", k_dynamic_hello, sizeof(k_dynamic_hello), 0,
                  k_hello, sizeof(k_hello) - 1u, QW_STATUS_OK, NULL);
    /* The budget boundary is exact: 17 bytes fit, one fewer does not. */
    check_inflate("dynamic/budget-exact", k_dynamic_hello,
                  sizeof(k_dynamic_hello), sizeof(k_hello) - 1u, k_hello,
                  sizeof(k_hello) - 1u, QW_STATUS_OK, NULL);
    check_inflate("dynamic/budget-short", k_dynamic_hello,
                  sizeof(k_dynamic_hello), sizeof(k_hello) - 2u, NULL, 0,
                  QW_STATUS_ERR_RESOURCE_LIMIT, "flate/budget");
}

static void check_repetitive(void) {
    check_inflate("repeat", k_repeat, sizeof(k_repeat), 0, k_repeat_expected,
                  QW_TEST_REPEAT_SIZE, QW_STATUS_OK, NULL);
}

static void check_raw_deflate(void) {
    check_inflate("raw", k_raw_quick, sizeof(k_raw_quick), 0, k_quick_payload,
                  sizeof(k_quick_payload) - 1u, QW_STATUS_OK, NULL);
}

static void check_empty_payload(void) {
    check_inflate("empty/zlib", k_empty_zlib, sizeof(k_empty_zlib), 0, NULL, 0,
                  QW_STATUS_OK, NULL);
    check_inflate("empty/raw", k_empty_raw, sizeof(k_empty_raw), 0, NULL, 0,
                  QW_STATUS_OK, NULL);
}

static void check_multiblock(void) {
    check_inflate("multiblock", k_multiblock, sizeof(k_multiblock), 0,
                  k_multiblock_payload, sizeof(k_multiblock_payload) - 1u,
                  QW_STATUS_OK, NULL);
}

static void check_truncated_stream(void) {
    QwBuffer out;
    QwError error;
    int result;

    qw_buffer_init(&out);
    qw_error_clear(&error);
    result = qw_inflate(k_truncated, sizeof(k_truncated), 0, &out, &error);
    CHECK(result == QW_STATUS_ERR_FORMAT);
    check_error(&error, QW_STATUS_ERR_FORMAT, "flate/truncated");
    /* Partial output is allowed to remain; it must be a true prefix. */
    CHECK(out.size <= QW_TEST_REPEAT_SIZE);
    if (out.size > 0u) {
        CHECK(out.data != NULL);
        CHECK(memcmp(out.data, k_repeat_expected, out.size) == 0);
    }
    qw_buffer_free(&out);
}

static void check_corrupt_stream(void) {
    QwBuffer out;
    QwError error;
    int result;

    check_inflate("reserved-block", k_reserved_block, sizeof(k_reserved_block),
                  0, NULL, 0, QW_STATUS_ERR_FORMAT, "flate/corrupt");

    /* A flipped payload byte in a stored block is a checksum mismatch. */
    qw_buffer_init(&out);
    qw_error_clear(&error);
    result = qw_inflate(k_stored_corrupt, sizeof(k_stored_corrupt), 0, &out,
                        &error);
    CHECK(result == QW_STATUS_ERR_FORMAT);
    CHECK(error.status == QW_STATUS_ERR_FORMAT);
    CHECK(strcmp(error.code, "flate/corrupt") == 0 ||
          strcmp(error.code, "flate/checksum") == 0);
    qw_buffer_free(&out);

    /* A corrupt header byte must fail cleanly, never crash. */
    qw_buffer_init(&out);
    qw_error_clear(&error);
    result = qw_inflate(k_random, sizeof(k_random), 0, &out, &error);
    CHECK(result == QW_STATUS_ERR_FORMAT ||
          result == QW_STATUS_ERR_INVALID_ARGUMENT);
    if (result == QW_STATUS_ERR_FORMAT) {
        CHECK(error.status == QW_STATUS_ERR_FORMAT);
        CHECK(strncmp(error.code, "flate/", 6) == 0);
    }
    qw_buffer_free(&out);
}

static void check_checksum_mismatch(void) {
    check_inflate("checksum", k_bad_adler, sizeof(k_bad_adler), 0, NULL, 0,
                  QW_STATUS_ERR_FORMAT, "flate/checksum");
}

static void check_budget(void) {
    QwBuffer out;
    QwError error;
    int result;

    qw_buffer_init(&out);
    qw_error_clear(&error);
    result = qw_inflate(k_budget, sizeof(k_budget), 100u, &out, &error);
    CHECK(result == QW_STATUS_ERR_RESOURCE_LIMIT);
    check_error(&error, QW_STATUS_ERR_RESOURCE_LIMIT, "flate/budget");
    /* The decoder must stop without appending more than the budget. */
    CHECK(out.size <= 100u);
    qw_buffer_free(&out);
}

static void check_dictionary(void) {
    check_inflate("dictionary", k_dictionary, sizeof(k_dictionary), 0, NULL, 0,
                  QW_STATUS_ERR_UNSUPPORTED, "flate/dictionary");
}

static void check_invalid_arguments(void) {
    QwBuffer out;
    QwError error;
    int result;

    qw_buffer_init(&out);
    qw_error_clear(&error);
    result = qw_inflate(NULL, 0, 0, &out, &error);
    CHECK(result == QW_STATUS_ERR_INVALID_ARGUMENT);
    check_error(&error, QW_STATUS_ERR_INVALID_ARGUMENT,
                "flate/invalid_argument");
    CHECK(out.size == 0u);
    qw_buffer_free(&out);

    qw_buffer_init(&out);
    qw_error_clear(&error);
    result = qw_inflate(k_fixed_hello, 0, 0, &out, &error);
    CHECK(result == QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(error.status == QW_STATUS_ERR_INVALID_ARGUMENT);
    qw_buffer_free(&out);

    qw_buffer_init(&out);
    qw_error_clear(&error);
    result = qw_inflate(k_fixed_hello, sizeof(k_fixed_hello), 0, NULL, &error);
    CHECK(result == QW_STATUS_ERR_INVALID_ARGUMENT);
    CHECK(error.status == QW_STATUS_ERR_INVALID_ARGUMENT);
    qw_buffer_free(&out);

    /* A missing error sink must be tolerated. */
    qw_buffer_init(&out);
    result = qw_inflate(NULL, 0, 0, &out, NULL);
    CHECK(result == QW_STATUS_ERR_INVALID_ARGUMENT);
    qw_buffer_free(&out);
}

static void check_append(void) {
    QwBuffer out;
    QwError error;
    int result;
    static const char prefix[] = "PREFIX:";

    qw_buffer_init(&out);
    CHECK_OK(qw_buffer_append(&out, prefix, sizeof(prefix) - 1u));
    qw_error_clear(&error);
    result = qw_inflate(k_dynamic_hello, sizeof(k_dynamic_hello), 0, &out,
                        &error);
    CHECK(result == QW_STATUS_OK);
    CHECK(out.size == (sizeof(prefix) - 1u) + (sizeof(k_hello) - 1u));
    if (out.size == (sizeof(prefix) - 1u) + (sizeof(k_hello) - 1u)) {
        CHECK(memcmp(out.data, prefix, sizeof(prefix) - 1u) == 0);
        CHECK(memcmp(out.data + (sizeof(prefix) - 1u), k_hello,
                     sizeof(k_hello) - 1u) == 0);
    }
    qw_buffer_free(&out);
}

static void check_failure_keeps_partial(void) {
    QwBuffer out;
    QwError error;
    int result;

    qw_buffer_init(&out);
    CHECK_OK(qw_buffer_append(&out, "PREFIX", 6u));
    qw_error_clear(&error);
    result = qw_inflate(k_truncated, sizeof(k_truncated), 0, &out, &error);
    CHECK(result == QW_STATUS_ERR_FORMAT);
    /* The truncated vector decodes most of its 100 KiB before the input
     * ends, so the failed call must leave that partial output in `out` for
     * the caller to inspect and free. */
    CHECK(out.size > 6u);
    if (out.size >= 6u) {
        CHECK(memcmp(out.data, "PREFIX", 6u) == 0);
        CHECK(out.size - 6u <= QW_TEST_REPEAT_SIZE);
        if (out.size - 6u <= QW_TEST_REPEAT_SIZE) {
            CHECK(memcmp(out.data + 6u, k_repeat_expected, out.size - 6u) == 0);
        }
    }
    qw_buffer_free(&out);
}

static void check_mutation_sweep(void) {
    uint8_t mutated[sizeof(k_fixed_hello)];
    size_t i;

    for (i = 0; i < sizeof(k_fixed_hello); i++) {
        QwBuffer out;
        QwError error;
        int result;

        memcpy(mutated, k_fixed_hello, sizeof(k_fixed_hello));
        mutated[i] ^= 0xFFu;
        qw_buffer_init(&out);
        qw_error_clear(&error);
        result = qw_inflate(mutated, sizeof(mutated), 4096u, &out, &error);
        CHECK(result == QW_STATUS_OK || result == QW_STATUS_ERR_FORMAT ||
              result == QW_STATUS_ERR_RESOURCE_LIMIT ||
              result == QW_STATUS_ERR_UNSUPPORTED);
        CHECK(out.size <= out.capacity);
        if (result != QW_STATUS_OK) {
            CHECK(error.status == (QwStatus)result);
        }
        qw_buffer_free(&out);
    }
}

int main(void) {
    fill_repeat_expected();
    check_stored_block();
    check_fixed_huffman();
    check_dynamic_huffman();
    check_repetitive();
    check_raw_deflate();
    check_empty_payload();
    check_multiblock();
    check_truncated_stream();
    check_corrupt_stream();
    check_checksum_mismatch();
    check_budget();
    check_dictionary();
    check_invalid_arguments();
    check_append();
    check_failure_keeps_partial();
    check_mutation_sweep();

    if (g_failures != 0) {
        fprintf(stderr, "%d flate check(s) failed\n", g_failures);
        return 1;
    }
    printf("quirewise_flate: all checks passed\n");
    return 0;
}
