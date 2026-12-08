#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "quirewise/core/serialize.h"
#include "internal.h"

/*
 * IR v1 JSON parser (V0.4_PLAN.md §5.6).
 *
 * This file contains a complete, self-contained recursive-descent JSON reader
 * plus the schema mapping of the canonical JSON emitted by json_write.c back
 * into the Document IR through the public builder API. It is deliberately
 * strict about JSON syntax and deliberately forgiving about unknown object
 * members: unknown members are skipped so that adding fields to the schema does
 * not break older readers.
 *
 * The reader has no mutable global state and allocates only from the document
 * arena (the builder owns it), so a parse can run concurrently with other
 * parses and produces deterministic results.
 *
 * Resource guards (V0.4_PLAN.md §9): nesting depth, input size, decoded string
 * size, numeric token size and container item count are all bounded, so
 * pathological input fails with a clean QwError instead of exhausting the
 * stack or the heap.
 */

/* ------------------------------------------------------------- limits --- */

#define QW_JSON_MAX_DEPTH 256u
#define QW_JSON_MAX_INPUT_BYTES ((uint64_t)1u << 30)
#define QW_JSON_MAX_STRING_BYTES ((size_t)256u * 1024u * 1024u)
#define QW_JSON_MAX_ELEMENTS ((size_t)16u * 1024u * 1024u)
#define QW_JSON_MAX_NUMBER_CHARS 4096u
#define QW_JSON_KEY_BUFFER 48u

#define QW_JSON_NAME_COUNT(array) (sizeof(array) / sizeof((array)[0]))

/* -------------------------------------------------------- parser state --- */

typedef struct QwJsonParser {
    const char *begin;
    const char *cur;
    const char *end;
    QwArena *arena;
    QwError *error;
    QwStatus status;
    unsigned int depth;
    size_t container_count[QW_JSON_MAX_DEPTH + 1u];
} QwJsonParser;

typedef struct QwJsonNumber {
    const char *text;
    size_t length;
    int negative;
    int is_integer;
} QwJsonNumber;

static int qw_json_scan_string(QwJsonParser *p, char *out, size_t capacity,
                               size_t *out_length);

/* ---------------------------------------------------------- diagnostics -- */

static void qw_json_fail(QwJsonParser *p, QwStatus status, const char *code,
                         const char *message) {
    char location[64];
    unsigned long long offset;

    if (p->status != QW_STATUS_OK) {
        return;
    }
    p->status = status;
    offset = (unsigned long long)(p->cur - p->begin);
    snprintf(location, sizeof(location), "byte %llu", offset);
    if (p->error != NULL) {
        qw_error_set(p->error, status, code, message);
        qw_error_set_location(p->error, location);
    }
}

static void qw_json_fail_syntax(QwJsonParser *p, const char *message) {
    qw_json_fail(p, QW_STATUS_ERR_FORMAT, "json/syntax", message);
}

static void qw_json_fail_oom(QwJsonParser *p) {
    qw_json_fail(p, QW_STATUS_ERR_OUT_OF_MEMORY, "json/out_of_memory",
                 "out of memory while parsing the document");
}

static void qw_json_fail_limit(QwJsonParser *p, const char *code,
                               const char *message) {
    qw_json_fail(p, QW_STATUS_ERR_RESOURCE_LIMIT, code, message);
}

static int qw_json_failed(const QwJsonParser *p) {
    return p->status != QW_STATUS_OK;
}

/* --------------------------------------------------------- cursor/util --- */

static void qw_json_skip_ws(QwJsonParser *p) {
    while (p->cur < p->end) {
        unsigned char c = (unsigned char)*p->cur;
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            p->cur++;
        } else {
            break;
        }
    }
}

static int qw_json_peek(const QwJsonParser *p) {
    if (p->cur >= p->end) {
        return -1;
    }
    return (int)(unsigned char)*p->cur;
}

static int qw_json_expect_char(QwJsonParser *p, char expected) {
    qw_json_skip_ws(p);
    if (qw_json_failed(p)) {
        return -1;
    }
    if (p->cur >= p->end || *p->cur != expected) {
        qw_json_fail_syntax(p, "unexpected character");
        return -1;
    }
    p->cur++;
    return 0;
}

static int qw_json_expect_literal(QwJsonParser *p, const char *literal) {
    size_t length = strlen(literal);
    if ((size_t)(p->end - p->cur) < length ||
        memcmp(p->cur, literal, length) != 0) {
        qw_json_fail_syntax(p, "unexpected literal");
        return -1;
    }
    p->cur += length;
    return 0;
}

/* Consumes a JSON null when present. Returns 1 when consumed, 0 otherwise. */
static int qw_json_try_null(QwJsonParser *p) {
    if (qw_json_failed(p)) {
        return -1;
    }
    qw_json_skip_ws(p);
    if (p->cur < p->end && *p->cur == 'n') {
        if (qw_json_expect_literal(p, "null") != 0) {
            return -1;
        }
        return 1;
    }
    return 0;
}

static int qw_json_key_is(const char *key, size_t key_length,
                          const char *literal) {
    size_t literal_length = strlen(literal);
    return key_length == literal_length &&
           memcmp(key, literal, literal_length) == 0;
}

/* ----------------------------------------------------------- containers -- */

static int qw_json_enter_container(QwJsonParser *p) {
    if (p->depth >= QW_JSON_MAX_DEPTH) {
        qw_json_fail_limit(p, "json/depth_limit",
                           "JSON nesting depth exceeds the parser limit");
        return -1;
    }
    p->depth++;
    p->container_count[p->depth] = 0;
    return 0;
}

static int qw_json_count_item(QwJsonParser *p) {
    p->container_count[p->depth]++;
    if (p->container_count[p->depth] > QW_JSON_MAX_ELEMENTS) {
        qw_json_fail_limit(p, "json/resource_limit",
                           "JSON container holds too many items");
        return -1;
    }
    return 0;
}

static int qw_json_object_begin(QwJsonParser *p) {
    if (qw_json_expect_char(p, '{') != 0) {
        return -1;
    }
    return qw_json_enter_container(p);
}

/* Returns 1 with the member key when a member follows, 0 when the object ends,
 * -1 on malformed input. The decoded key is copied into `key` (truncated to
 * `key_capacity`); `key_length` always receives the full decoded length. */
static int qw_json_object_member(QwJsonParser *p, int *first, char *key,
                                 size_t key_capacity, size_t *key_length) {
    if (qw_json_failed(p)) {
        return -1;
    }
    qw_json_skip_ws(p);
    if (p->cur >= p->end) {
        qw_json_fail_syntax(p, "unterminated object");
        return -1;
    }
    if (!*first) {
        if (*p->cur == '}') {
            p->cur++;
            p->depth--;
            return 0;
        }
        if (*p->cur != ',') {
            qw_json_fail_syntax(p, "expected ',' or '}'");
            return -1;
        }
        p->cur++;
        qw_json_skip_ws(p);
    } else {
        *first = 0;
        if (*p->cur == '}') {
            p->cur++;
            p->depth--;
            return 0;
        }
    }
    if (qw_json_count_item(p) != 0) {
        return -1;
    }
    if (qw_json_scan_string(p, key, key_capacity, key_length) != 0) {
        return -1;
    }
    qw_json_skip_ws(p);
    if (p->cur >= p->end || *p->cur != ':') {
        qw_json_fail_syntax(p, "expected ':' after an object key");
        return -1;
    }
    p->cur++;
    return 1;
}

static int qw_json_array_begin(QwJsonParser *p) {
    if (qw_json_expect_char(p, '[') != 0) {
        return -1;
    }
    return qw_json_enter_container(p);
}

/* Returns 1 when a value follows, 0 when the array ends, -1 on malformed
 * input. */
static int qw_json_array_next(QwJsonParser *p, int *first) {
    if (qw_json_failed(p)) {
        return -1;
    }
    qw_json_skip_ws(p);
    if (p->cur >= p->end) {
        qw_json_fail_syntax(p, "unterminated array");
        return -1;
    }
    if (!*first) {
        if (*p->cur == ']') {
            p->cur++;
            p->depth--;
            return 0;
        }
        if (*p->cur != ',') {
            qw_json_fail_syntax(p, "expected ',' or ']'");
            return -1;
        }
        p->cur++;
        qw_json_skip_ws(p);
        if (p->cur >= p->end || *p->cur == ']') {
            qw_json_fail_syntax(p, "expected a value after ','");
            return -1;
        }
    } else {
        *first = 0;
        if (*p->cur == ']') {
            p->cur++;
            p->depth--;
            return 0;
        }
    }
    if (qw_json_count_item(p) != 0) {
        return -1;
    }
    return 1;
}

/* ------------------------------------------------------------- strings -- */

static size_t qw_json_utf8_encode(unsigned int code_point, char bytes[4]) {
    if (code_point < 0x80u) {
        bytes[0] = (char)code_point;
        return 1;
    }
    if (code_point < 0x800u) {
        bytes[0] = (char)(0xC0u | (code_point >> 6));
        bytes[1] = (char)(0x80u | (code_point & 0x3Fu));
        return 2;
    }
    if (code_point < 0x10000u) {
        bytes[0] = (char)(0xE0u | (code_point >> 12));
        bytes[1] = (char)(0x80u | ((code_point >> 6) & 0x3Fu));
        bytes[2] = (char)(0x80u | (code_point & 0x3Fu));
        return 3;
    }
    bytes[0] = (char)(0xF0u | (code_point >> 18));
    bytes[1] = (char)(0x80u | ((code_point >> 12) & 0x3Fu));
    bytes[2] = (char)(0x80u | ((code_point >> 6) & 0x3Fu));
    bytes[3] = (char)(0x80u | (code_point & 0x3Fu));
    return 4;
}

static int qw_json_hex4(QwJsonParser *p, unsigned int *value) {
    unsigned int result = 0;
    int i;

    if ((size_t)(p->end - p->cur) < 4u) {
        qw_json_fail_syntax(p, "truncated \\u escape");
        return -1;
    }
    for (i = 0; i < 4; i++) {
        unsigned char c = (unsigned char)*p->cur++;
        unsigned int digit;
        if (c >= '0' && c <= '9') {
            digit = (unsigned int)(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            digit = (unsigned int)(c - 'a') + 10u;
        } else if (c >= 'A' && c <= 'F') {
            digit = (unsigned int)(c - 'A') + 10u;
        } else {
            qw_json_fail_syntax(p, "invalid hexadecimal digit in a \\u escape");
            return -1;
        }
        result = (result << 4) | digit;
    }
    *value = result;
    return 0;
}

#define QW_JSON_EMIT_BYTE(value)                                              \
    do {                                                                      \
        if (out != NULL && produced + 1u < capacity) {                        \
            out[produced] = (char)(value);                                    \
        }                                                                     \
        produced++;                                                           \
    } while (0)

/*
 * Validates a JSON string starting at the cursor and optionally copies up to
 * `capacity - 1` decoded UTF-8 bytes into `out` (always NUL terminated when
 * `capacity > 0`). `out_length` receives the full decoded length. Passing
 * `out == NULL` turns this into a pure scan used by the value skipper.
 */
static int qw_json_scan_string(QwJsonParser *p, char *out, size_t capacity,
                               size_t *out_length) {
    size_t produced = 0;

    if (qw_json_failed(p)) {
        return -1;
    }
    qw_json_skip_ws(p);
    if (p->cur >= p->end || *p->cur != '"') {
        qw_json_fail_syntax(p, "expected a string");
        return -1;
    }
    p->cur++;
    for (;;) {
        unsigned char c;
        if (p->cur >= p->end) {
            qw_json_fail_syntax(p, "unterminated string");
            return -1;
        }
        c = (unsigned char)*p->cur++;
        if (c == '"') {
            break;
        }
        if (c == '\\') {
            unsigned char escape;
            if (p->cur >= p->end) {
                qw_json_fail_syntax(p, "unterminated escape sequence");
                return -1;
            }
            escape = (unsigned char)*p->cur++;
            switch (escape) {
            case '"':
                QW_JSON_EMIT_BYTE('"');
                break;
            case '\\':
                QW_JSON_EMIT_BYTE('\\');
                break;
            case '/':
                QW_JSON_EMIT_BYTE('/');
                break;
            case 'b':
                QW_JSON_EMIT_BYTE('\b');
                break;
            case 'f':
                QW_JSON_EMIT_BYTE('\f');
                break;
            case 'n':
                QW_JSON_EMIT_BYTE('\n');
                break;
            case 'r':
                QW_JSON_EMIT_BYTE('\r');
                break;
            case 't':
                QW_JSON_EMIT_BYTE('\t');
                break;
            case 'u': {
                unsigned int unit;
                unsigned int code_point;
                if (qw_json_hex4(p, &unit) != 0) {
                    return -1;
                }
                if (unit >= 0xDC00u && unit <= 0xDFFFu) {
                    qw_json_fail_syntax(p, "lone low surrogate in a \\u escape");
                    return -1;
                }
                if (unit >= 0xD800u && unit <= 0xDBFFu) {
                    unsigned int low;
                    if (p->cur >= p->end || *p->cur != '\\') {
                        qw_json_fail_syntax(p, "unpaired high surrogate in a \\u escape");
                        return -1;
                    }
                    p->cur++;
                    if (p->cur >= p->end || *p->cur != 'u') {
                        qw_json_fail_syntax(p, "unpaired high surrogate in a \\u escape");
                        return -1;
                    }
                    p->cur++;
                    if (qw_json_hex4(p, &low) != 0) {
                        return -1;
                    }
                    if (low < 0xDC00u || low > 0xDFFFu) {
                        qw_json_fail_syntax(p, "invalid surrogate pair");
                        return -1;
                    }
                    code_point = 0x10000u +
                                 ((unit - 0xD800u) << 10) +
                                 (low - 0xDC00u);
                } else if (unit == 0u) {
                    qw_json_fail_syntax(p,
                                        "NUL characters cannot be represented in the IR");
                    return -1;
                } else {
                    code_point = unit;
                }
                {
                    char utf8[4];
                    size_t encoded = qw_json_utf8_encode(code_point, utf8);
                    size_t i;
                    for (i = 0; i < encoded; i++) {
                        QW_JSON_EMIT_BYTE(utf8[i]);
                    }
                }
                break;
            }
            default:
                qw_json_fail_syntax(p, "invalid escape sequence");
                return -1;
            }
            continue;
        }
        if (c < 0x20u) {
            qw_json_fail_syntax(p, "unescaped control character in a string");
            return -1;
        }
        QW_JSON_EMIT_BYTE(c);
    }
    if (out != NULL && capacity > 0u) {
        size_t terminator = produced < capacity ? produced : capacity - 1u;
        out[terminator] = '\0';
    }
    if (produced > QW_JSON_MAX_STRING_BYTES) {
        qw_json_fail_limit(p, "json/resource_limit",
                           "decoded JSON string exceeds the parser limit");
        return -1;
    }
    if (out_length != NULL) {
        *out_length = produced;
    }
    return 0;
}

#undef QW_JSON_EMIT_BYTE

/* Reads a string and duplicates it into the document arena. */
static int qw_json_read_string(QwJsonParser *p, const char **out_text,
                               size_t *out_length) {
    const char *resume;
    size_t length = 0;
    char *text;

    if (out_text != NULL) {
        *out_text = NULL;
    }
    if (qw_json_failed(p)) {
        return -1;
    }
    qw_json_skip_ws(p);
    if (p->cur >= p->end || *p->cur != '"') {
        qw_json_fail_syntax(p, "expected a string");
        return -1;
    }
    resume = p->cur;
    if (qw_json_scan_string(p, NULL, 0u, &length) != 0) {
        return -1;
    }
    text = (char *)qw_arena_alloc(p->arena, length + 1u, 1u);
    if (text == NULL) {
        qw_json_fail_oom(p);
        return -1;
    }
    p->cur = resume;
    if (qw_json_scan_string(p, text, length + 1u, &length) != 0) {
        return -1;
    }
    if (out_text != NULL) {
        *out_text = text;
    }
    if (out_length != NULL) {
        *out_length = length;
    }
    return 0;
}

/* ------------------------------------------------------------- numbers -- */

static int qw_json_is_digit(char c) {
    return c >= '0' && c <= '9';
}

static int qw_json_scan_number(QwJsonParser *p, QwJsonNumber *number) {
    const char *start;
    int negative = 0;
    int is_integer = 1;

    if (qw_json_failed(p)) {
        return -1;
    }
    qw_json_skip_ws(p);
    if (p->cur >= p->end) {
        qw_json_fail_syntax(p, "expected a number");
        return -1;
    }
    start = p->cur;
    if (*p->cur == '-') {
        negative = 1;
        p->cur++;
    }
    if (p->cur >= p->end) {
        qw_json_fail_syntax(p, "truncated number");
        return -1;
    }
    if (*p->cur == '0') {
        p->cur++;
    } else if (*p->cur >= '1' && *p->cur <= '9') {
        while (p->cur < p->end && qw_json_is_digit(*p->cur)) {
            p->cur++;
        }
    } else {
        qw_json_fail_syntax(p, "expected a digit");
        return -1;
    }
    if (p->cur < p->end && *p->cur == '.') {
        is_integer = 0;
        p->cur++;
        if (p->cur >= p->end || !qw_json_is_digit(*p->cur)) {
            qw_json_fail_syntax(p, "expected a digit after '.'");
            return -1;
        }
        while (p->cur < p->end && qw_json_is_digit(*p->cur)) {
            p->cur++;
        }
    }
    if (p->cur < p->end && (*p->cur == 'e' || *p->cur == 'E')) {
        is_integer = 0;
        p->cur++;
        if (p->cur < p->end && (*p->cur == '+' || *p->cur == '-')) {
            p->cur++;
        }
        if (p->cur >= p->end || !qw_json_is_digit(*p->cur)) {
            qw_json_fail_syntax(p, "expected a digit in the exponent");
            return -1;
        }
        while (p->cur < p->end && qw_json_is_digit(*p->cur)) {
            p->cur++;
        }
    }
    number->text = start;
    number->length = (size_t)(p->cur - start);
    number->negative = negative;
    number->is_integer = is_integer;
    if (number->length > QW_JSON_MAX_NUMBER_CHARS) {
        qw_json_fail_limit(p, "json/resource_limit",
                           "JSON number token exceeds the parser limit");
        return -1;
    }
    return 0;
}

/* Locale independent fallback for hosts that install a non-C LC_NUMERIC. */
static double qw_json_manual_double(const char *text, size_t length) {
    long double value = 0.0L;
    long double fraction = 0.1L;
    long double scale = 1.0L;
    int negative = 0;
    int in_fraction = 0;
    int in_exponent = 0;
    int exponent_negative = 0;
    int exponent = 0;
    size_t i = 0;
    int k;

    if (length > 0u && text[0] == '-') {
        negative = 1;
        i = 1u;
    }
    for (; i < length; i++) {
        char c = text[i];
        if (c == '.') {
            in_fraction = 1;
            continue;
        }
        if (c == 'e' || c == 'E') {
            in_exponent = 1;
            if (i + 1u < length && (text[i + 1u] == '+' || text[i + 1u] == '-')) {
                exponent_negative = text[i + 1u] == '-';
                i++;
            }
            continue;
        }
        if (!qw_json_is_digit(c)) {
            break;
        }
        if (in_exponent) {
            if (exponent < 100000) {
                exponent = exponent * 10 + (int)(c - '0');
            }
        } else if (in_fraction) {
            value += (long double)(c - '0') * fraction;
            fraction *= 0.1L;
        } else {
            value = value * 10.0L + (long double)(c - '0');
        }
    }
    if (exponent_negative) {
        exponent = -exponent;
    }
    if (exponent > 500) {
        exponent = 500;
    } else if (exponent < -500) {
        exponent = -500;
    }
    for (k = 0; k < exponent; k++) {
        scale *= 10.0L;
    }
    for (k = 0; k < -exponent; k++) {
        scale /= 10.0L;
    }
    value *= scale;
    return (double)(negative ? -value : value);
}

static int qw_json_number_double(QwJsonParser *p, const QwJsonNumber *number,
                                 double *out) {
    char stack_buffer[128];
    char *buffer = stack_buffer;
    char *parsed_end = NULL;
    double value;

    if (number->length + 1u > sizeof(stack_buffer)) {
        buffer = (char *)qw_arena_alloc(p->arena, number->length + 1u, 1u);
        if (buffer == NULL) {
            qw_json_fail_oom(p);
            return -1;
        }
    }
    memcpy(buffer, number->text, number->length);
    buffer[number->length] = '\0';
    value = strtod(buffer, &parsed_end);
    if (parsed_end != buffer + number->length) {
        /* strtod stopped early: the C locale does not use '.' as the decimal
         * point (or the host has a custom numeric locale). Decode manually so
         * parsing stays deterministic. */
        value = qw_json_manual_double(number->text, number->length);
    }
    *out = value;
    return 0;
}

static int qw_json_number_u64(QwJsonParser *p, const QwJsonNumber *number,
                              uint64_t *out) {
    uint64_t value = 0;
    size_t i;

    if (!number->is_integer || number->negative) {
        qw_json_fail_syntax(p, "expected a non-negative integer");
        return -1;
    }
    for (i = 0; i < number->length; i++) {
        uint64_t digit = (uint64_t)(number->text[i] - '0');
        if (value > (UINT64_MAX - digit) / 10u) {
            qw_json_fail_syntax(p, "integer is out of range");
            return -1;
        }
        value = value * 10u + digit;
    }
    *out = value;
    return 0;
}

static int qw_json_read_double(QwJsonParser *p, double *out) {
    QwJsonNumber number;
    if (qw_json_scan_number(p, &number) != 0) {
        return -1;
    }
    return qw_json_number_double(p, &number, out);
}

static int qw_json_read_u64(QwJsonParser *p, uint64_t *out) {
    QwJsonNumber number;
    if (qw_json_scan_number(p, &number) != 0) {
        return -1;
    }
    return qw_json_number_u64(p, &number, out);
}

static int qw_json_read_size(QwJsonParser *p, size_t *out) {
    uint64_t value;
    if (qw_json_read_u64(p, &value) != 0) {
        return -1;
    }
    if (value > (uint64_t)SIZE_MAX) {
        qw_json_fail_syntax(p, "integer does not fit in size_t");
        return -1;
    }
    *out = (size_t)value;
    return 0;
}

static int qw_json_read_int(QwJsonParser *p, int *out) {
    QwJsonNumber number;
    uint64_t magnitude = 0;
    size_t i;

    if (qw_json_scan_number(p, &number) != 0) {
        return -1;
    }
    if (!number.is_integer) {
        qw_json_fail_syntax(p, "expected an integer");
        return -1;
    }
    for (i = number.negative ? 1u : 0u; i < number.length; i++) {
        uint64_t digit = (uint64_t)(number.text[i] - '0');
        if (magnitude > (UINT64_MAX - digit) / 10u) {
            qw_json_fail_syntax(p, "integer is out of range");
            return -1;
        }
        magnitude = magnitude * 10u + digit;
    }
    if (number.negative) {
        if (magnitude > (uint64_t)INT_MAX + 1u) {
            qw_json_fail_syntax(p, "integer is out of range");
            return -1;
        }
        *out = magnitude == (uint64_t)INT_MAX + 1u
                   ? INT_MIN
                   : (int)(-(int64_t)magnitude);
    } else {
        if (magnitude > (uint64_t)INT_MAX) {
            qw_json_fail_syntax(p, "integer is out of range");
            return -1;
        }
        *out = (int)magnitude;
    }
    return 0;
}

static int qw_json_read_bool(QwJsonParser *p, int *out) {
    int c;

    if (qw_json_failed(p)) {
        return -1;
    }
    qw_json_skip_ws(p);
    c = qw_json_peek(p);
    if (c == 't') {
        if (qw_json_expect_literal(p, "true") != 0) {
            return -1;
        }
        *out = 1;
        return 0;
    }
    if (c == 'f') {
        if (qw_json_expect_literal(p, "false") != 0) {
            return -1;
        }
        *out = 0;
        return 0;
    }
    qw_json_fail_syntax(p, "expected 'true' or 'false'");
    return -1;
}

/* --------------------------------------------------- optional accessors -- */

static int qw_json_opt_string(QwJsonParser *p, const char **out_text) {
    int is_null = qw_json_try_null(p);
    if (is_null < 0) {
        return -1;
    }
    if (is_null) {
        *out_text = NULL;
        return 0;
    }
    return qw_json_read_string(p, out_text, NULL);
}

static int qw_json_opt_double(QwJsonParser *p, double *out, int *has_value) {
    int is_null = qw_json_try_null(p);
    if (is_null < 0) {
        return -1;
    }
    if (is_null) {
        *has_value = 0;
        return 0;
    }
    if (qw_json_read_double(p, out) != 0) {
        return -1;
    }
    *has_value = 1;
    return 0;
}

static int qw_json_opt_u64(QwJsonParser *p, uint64_t *out, int *has_value) {
    int is_null = qw_json_try_null(p);
    if (is_null < 0) {
        return -1;
    }
    if (is_null) {
        *has_value = 0;
        return 0;
    }
    if (qw_json_read_u64(p, out) != 0) {
        return -1;
    }
    *has_value = 1;
    return 0;
}

static int qw_json_opt_size(QwJsonParser *p, size_t *out, int *has_value) {
    uint64_t value;
    int has = 0;
    if (qw_json_opt_u64(p, &value, &has) != 0) {
        return -1;
    }
    if (has) {
        if (value > (uint64_t)SIZE_MAX) {
            qw_json_fail_syntax(p, "integer does not fit in size_t");
            return -1;
        }
        *out = (size_t)value;
    }
    *has_value = has;
    return 0;
}

static int qw_json_opt_int(QwJsonParser *p, int *out, int *has_value) {
    int is_null = qw_json_try_null(p);
    if (is_null < 0) {
        return -1;
    }
    if (is_null) {
        *has_value = 0;
        return 0;
    }
    if (qw_json_read_int(p, out) != 0) {
        return -1;
    }
    *has_value = 1;
    return 0;
}

static int qw_json_opt_bool(QwJsonParser *p, int *out, int *has_value) {
    int is_null = qw_json_try_null(p);
    if (is_null < 0) {
        return -1;
    }
    if (is_null) {
        *has_value = 0;
        return 0;
    }
    if (qw_json_read_bool(p, out) != 0) {
        return -1;
    }
    *has_value = 1;
    return 0;
}

static int qw_json_opt_color(QwJsonParser *p, uint32_t *out, int *has_value) {
    int is_null = qw_json_try_null(p);
    if (is_null < 0) {
        return -1;
    }
    if (is_null) {
        *has_value = 0;
        return 0;
    }
    {
        char buffer[16];
        size_t length = 0;
        uint32_t value = 0;
        size_t i;
        if (qw_json_scan_string(p, buffer, sizeof(buffer), &length) != 0) {
            return -1;
        }
        if (length != 9u || buffer[0] != '#') {
            qw_json_fail_syntax(p, "expected a \"#aarrggbb\" color");
            return -1;
        }
        for (i = 1u; i < 9u; i++) {
            unsigned char c = (unsigned char)buffer[i];
            uint32_t digit;
            if (c >= '0' && c <= '9') {
                digit = (uint32_t)(c - '0');
            } else if (c >= 'a' && c <= 'f') {
                digit = (uint32_t)(c - 'a') + 10u;
            } else if (c >= 'A' && c <= 'F') {
                digit = (uint32_t)(c - 'A') + 10u;
            } else {
                qw_json_fail_syntax(p, "invalid hexadecimal digit in a color");
                return -1;
            }
            value = (value << 4) | digit;
        }
        *out = value;
        *has_value = 1;
        return 0;
    }
}

static int qw_json_opt_bbox(QwJsonParser *p, QwBBox *out, int *has_value) {
    int is_null = qw_json_try_null(p);
    if (is_null < 0) {
        return -1;
    }
    if (is_null) {
        *has_value = 0;
        return 0;
    }
    {
        int first = 1;
        int status;
        size_t index = 0;
        double values[4] = {0.0, 0.0, 0.0, 0.0};
        if (qw_json_array_begin(p) != 0) {
            return -1;
        }
        while ((status = qw_json_array_next(p, &first)) == 1) {
            if (index >= 4u) {
                qw_json_fail_syntax(p, "bounding box has too many elements");
                return -1;
            }
            if (qw_json_read_double(p, &values[index]) != 0) {
                return -1;
            }
            index++;
        }
        if (status < 0) {
            return -1;
        }
        if (index != 4u) {
            qw_json_fail_syntax(p, "bounding box must have four elements");
            return -1;
        }
        out->x0 = values[0];
        out->y0 = values[1];
        out->x1 = values[2];
        out->y1 = values[3];
        *has_value = 1;
        return 0;
    }
}

static int qw_json_read_matrix(QwJsonParser *p, QwMatrix *out) {
    int first = 1;
    int status;
    size_t index = 0;
    double values[6] = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0};

    if (qw_json_array_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_array_next(p, &first)) == 1) {
        if (index >= 6u) {
            qw_json_fail_syntax(p, "transform has too many elements");
            return -1;
        }
        if (qw_json_read_double(p, &values[index]) != 0) {
            return -1;
        }
        index++;
    }
    if (status < 0) {
        return -1;
    }
    if (index != 6u) {
        qw_json_fail_syntax(p, "transform must have six elements");
        return -1;
    }
    out->a = values[0];
    out->b = values[1];
    out->c = values[2];
    out->d = values[3];
    out->e = values[4];
    out->f = values[5];
    return 0;
}

/* ----------------------------------------------------------- enumerations */

static const char *const qw_json_block_kind_names[] = {
    "paragraph", "heading",  "list", "table",  "figure", "caption",
    "quote",     "code",     "footnote", "hr", "page_break"};

static const char *const qw_json_fixed_kind_names[] = {"text", "image", "path",
                                                       "table"};

static const char *const qw_json_shape_kind_names[] = {"text",  "image",
                                                       "table", "chart",
                                                       "path"};

static const char *const qw_json_list_kind_names[] = {"unordered", "ordered"};

static const char *const qw_json_sheet_kind_names[] = {
    "empty", "text", "number", "boolean", "error", "date"};

static const char *const qw_json_alignment_names[] = {"left", "center",
                                                      "right"};

static const char *const qw_json_link_kind_names[] = {
    "flow_to_fixed", "flow_table_to_sheet", "slide_to_fixed"};

static const char *const qw_json_loss_feature_names[] = {
    "text",   "layout", "style",  "table", "image",
    "link",   "footnote", "formula", "metadata"};

static const char *const qw_json_loss_severity_names[] = {
    "none", "cosmetic", "structural", "content"};

static const char *const qw_json_style_flag_names[] = {
    "bold", "italic", "underline", "strikethrough",
    "superscript", "subscript", "small_caps", "code"};

static int qw_json_name_index(const char *name, size_t length,
                              const char *const *names, size_t name_count) {
    size_t i;
    for (i = 0; i < name_count; i++) {
        const char *candidate = names[i];
        size_t candidate_length = strlen(candidate);
        if (candidate_length == length &&
            memcmp(name, candidate, length) == 0) {
            return (int)i;
        }
    }
    return -1;
}

static int qw_json_read_enum_index(QwJsonParser *p,
                                   const char *const *names,
                                   size_t name_count, int *out_index) {
    char buffer[32];
    size_t length = 0;
    int index;

    if (qw_json_scan_string(p, buffer, sizeof(buffer), &length) != 0) {
        return -1;
    }
    index = qw_json_name_index(buffer, length, names, name_count);
    if (index < 0) {
        qw_json_fail_syntax(p, "unknown value for an enumerated field");
        return -1;
    }
    *out_index = index;
    return 0;
}

/* ---------------------------------------------------------- value skip --- */

static int qw_json_skip_value(QwJsonParser *p) {
    int c;

    if (qw_json_failed(p)) {
        return -1;
    }
    qw_json_skip_ws(p);
    c = qw_json_peek(p);
    switch (c) {
    case '{': {
        int first = 1;
        int status;
        char key[QW_JSON_KEY_BUFFER];
        size_t key_length = 0;
        if (qw_json_object_begin(p) != 0) {
            return -1;
        }
        while ((status = qw_json_object_member(p, &first, key, sizeof(key),
                                               &key_length)) == 1) {
            if (qw_json_skip_value(p) != 0) {
                return -1;
            }
        }
        return status < 0 ? -1 : 0;
    }
    case '[': {
        int first = 1;
        int status;
        if (qw_json_array_begin(p) != 0) {
            return -1;
        }
        while ((status = qw_json_array_next(p, &first)) == 1) {
            if (qw_json_skip_value(p) != 0) {
                return -1;
            }
        }
        return status < 0 ? -1 : 0;
    }
    case '"':
        return qw_json_scan_string(p, NULL, 0u, NULL);
    case 't':
        return qw_json_expect_literal(p, "true");
    case 'f':
        return qw_json_expect_literal(p, "false");
    case 'n':
        return qw_json_expect_literal(p, "null");
    default: {
        QwJsonNumber number;
        return qw_json_scan_number(p, &number);
    }
    }
}

/* ------------------------------------------------------- schema: runs ---- */

static int qw_json_parse_style(QwJsonParser *p, QwTextStyle *style) {
    char key[QW_JSON_KEY_BUFFER];
    size_t key_length = 0;
    int first = 1;
    int status;

    if (qw_json_object_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_object_member(p, &first, key, sizeof(key),
                                           &key_length)) == 1) {
        if (qw_json_key_is(key, key_length, "font_family")) {
            if (qw_json_opt_string(p, &style->font_family) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "font_name")) {
            if (qw_json_opt_string(p, &style->font_name) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "language")) {
            if (qw_json_opt_string(p, &style->language) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "font_size")) {
            int has_value = 0;
            if (qw_json_opt_double(p, &style->font_size, &has_value) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "color")) {
            int has_value = 0;
            if (qw_json_opt_color(p, &style->color, &has_value) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "highlight_color")) {
            int has_value = 0;
            if (qw_json_opt_color(p, &style->highlight_color, &has_value) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "flags")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null) {
                int array_first = 1;
                int array_status;
                if (qw_json_array_begin(p) != 0) {
                    return -1;
                }
                while ((array_status = qw_json_array_next(p, &array_first)) == 1) {
                    int index = 0;
                    if (qw_json_read_enum_index(
                            p, qw_json_style_flag_names,
                            QW_JSON_NAME_COUNT(qw_json_style_flag_names),
                            &index) != 0) {
                        return -1;
                    }
                    style->flags |= 1u << (unsigned int)index;
                }
                if (array_status < 0) {
                    return -1;
                }
            }
        } else {
            if (qw_json_skip_value(p) != 0) {
                return -1;
            }
        }
    }
    return status < 0 ? -1 : 0;
}

static int qw_json_parse_run(QwJsonParser *p, QwRun *run) {
    char key[QW_JSON_KEY_BUFFER];
    size_t key_length = 0;
    int first = 1;
    int status;

    if (qw_json_object_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_object_member(p, &first, key, sizeof(key),
                                           &key_length)) == 1) {
        if (qw_json_key_is(key, key_length, "text")) {
            if (qw_json_opt_string(p, &run->text) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "style")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null && qw_json_parse_style(p, &run->style) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "href")) {
            if (qw_json_opt_string(p, &run->href) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "bbox")) {
            if (qw_json_opt_bbox(p, &run->bbox, &run->has_bbox) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "confidence")) {
            if (qw_json_opt_double(p, &run->confidence,
                                   &run->has_confidence) != 0) {
                return -1;
            }
        } else {
            if (qw_json_skip_value(p) != 0) {
                return -1;
            }
        }
    }
    return status < 0 ? -1 : 0;
}

/* Collects an array of runs into an arena vector (used by table cells). */
static int qw_json_parse_runs_vector(QwJsonParser *p, QwRun **out_runs,
                                     size_t *out_count) {
    QwRun *runs = NULL;
    size_t count = 0;
    size_t capacity = 0;
    int first = 1;
    int status;

    *out_runs = NULL;
    *out_count = 0;
    if (qw_json_array_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_array_next(p, &first)) == 1) {
        if (qw_grow_array(p->arena, (void **)&runs, &capacity, sizeof(QwRun),
                          count + 1u) != QW_STATUS_OK) {
            qw_json_fail_oom(p);
            return -1;
        }
        memset(&runs[count], 0, sizeof(QwRun));
        if (qw_json_parse_run(p, &runs[count]) != 0) {
            return -1;
        }
        count++;
    }
    if (status < 0) {
        return -1;
    }
    *out_runs = runs;
    *out_count = count;
    return 0;
}

/* ------------------------------------------------------ schema: images --- */

static int qw_json_parse_image(QwJsonParser *p, QwImage *image) {
    char key[QW_JSON_KEY_BUFFER];
    size_t key_length = 0;
    int first = 1;
    int status;

    memset(image, 0, sizeof(*image));
    if (qw_json_object_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_object_member(p, &first, key, sizeof(key),
                                           &key_length)) == 1) {
        if (qw_json_key_is(key, key_length, "media_type")) {
            if (qw_json_opt_string(p, &image->media_type) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "name")) {
            if (qw_json_opt_string(p, &image->name) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "href")) {
            if (qw_json_opt_string(p, &image->href) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "pixel_width")) {
            uint64_t value = 0;
            int has_value = 0;
            if (qw_json_opt_u64(p, &value, &has_value) != 0) {
                return -1;
            }
            if (has_value) {
                if (value > (uint64_t)UINT32_MAX) {
                    qw_json_fail_syntax(p, "image pixel width is out of range");
                    return -1;
                }
                image->pixel_width = (uint32_t)value;
            }
        } else if (qw_json_key_is(key, key_length, "pixel_height")) {
            uint64_t value = 0;
            int has_value = 0;
            if (qw_json_opt_u64(p, &value, &has_value) != 0) {
                return -1;
            }
            if (has_value) {
                if (value > (uint64_t)UINT32_MAX) {
                    qw_json_fail_syntax(p, "image pixel height is out of range");
                    return -1;
                }
                image->pixel_height = (uint32_t)value;
            }
        } else if (qw_json_key_is(key, key_length, "alt")) {
            if (qw_json_opt_string(p, &image->alt) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "data_base64")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null) {
                const char *text = NULL;
                size_t length = 0;
                uint8_t *data = NULL;
                size_t data_size = 0;
                int decode_status;
                if (qw_json_read_string(p, &text, &length) != 0) {
                    return -1;
                }
                decode_status =
                    qw_base64_decode(p->arena, text, length, &data, &data_size);
                if (decode_status == QW_STATUS_ERR_OUT_OF_MEMORY) {
                    qw_json_fail_oom(p);
                    return -1;
                }
                if (decode_status != QW_STATUS_OK) {
                    qw_json_fail_syntax(p, "invalid base64 image payload");
                    return -1;
                }
                image->data = data;
                image->size = data_size;
            }
        } else {
            if (qw_json_skip_value(p) != 0) {
                return -1;
            }
        }
    }
    return status < 0 ? -1 : 0;
}

/* ------------------------------------------------------- schema: tables -- */

static int qw_json_parse_table_cell(QwJsonParser *p, QwCell *cell) {
    char key[QW_JSON_KEY_BUFFER];
    size_t key_length = 0;
    int first = 1;
    int status;

    if (qw_json_object_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_object_member(p, &first, key, sizeof(key),
                                           &key_length)) == 1) {
        if (qw_json_key_is(key, key_length, "row")) {
            if (qw_json_read_size(p, &cell->row) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "column")) {
            if (qw_json_read_size(p, &cell->column) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "row_span")) {
            if (qw_json_read_size(p, &cell->row_span) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "column_span")) {
            if (qw_json_read_size(p, &cell->column_span) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "header")) {
            int has_value = 0;
            int value = 0;
            if (qw_json_opt_bool(p, &value, &has_value) != 0) {
                return -1;
            }
            if (has_value) {
                cell->is_header = value;
            }
        } else if (qw_json_key_is(key, key_length, "text")) {
            if (qw_json_opt_string(p, &cell->text) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "runs")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null &&
                qw_json_parse_runs_vector(p, &cell->runs,
                                          &cell->run_count) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "bbox")) {
            if (qw_json_opt_bbox(p, &cell->bbox, &cell->has_bbox) != 0) {
                return -1;
            }
        } else {
            if (qw_json_skip_value(p) != 0) {
                return -1;
            }
        }
    }
    return status < 0 ? -1 : 0;
}

static QwCell *qw_json_table_cell_target(QwTable *table, QwBlock *flow_owner,
                                         size_t row, size_t column) {
    if (flow_owner != NULL) {
        return qw_table_cell(flow_owner, row, column);
    }
    if (table == NULL || table->cells == NULL) {
        return NULL;
    }
    if (row >= table->row_count || column >= table->column_count) {
        return NULL;
    }
    return &table->cells[row * table->column_count + column];
}

static int qw_json_parse_table_cells(QwJsonParser *p, QwTable *table,
                                     QwBlock *flow_owner) {
    int first = 1;
    int status;

    if (qw_json_array_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_array_next(p, &first)) == 1) {
        QwCell cell;
        QwCell *target;
        memset(&cell, 0, sizeof(cell));
        cell.row_span = 1;
        cell.column_span = 1;
        if (qw_json_parse_table_cell(p, &cell) != 0) {
            return -1;
        }
        target = qw_json_table_cell_target(table, flow_owner, cell.row,
                                           cell.column);
        if (target != NULL) {
            *target = cell;
        }
    }
    return status < 0 ? -1 : 0;
}

/*
 * Parses a table payload. For flow blocks the storage is created through
 * qw_block_init_table (and located through qw_table_cell); fixed blocks and
 * shapes have no builder entry point for their table, so the cells are
 * allocated directly in the document arena.
 */
static int qw_json_parse_table(QwJsonParser *p, QwTable *target,
                               QwBlock *flow_owner) {
    QwTable *table = target;
    size_t rows = 0;
    size_t columns = 0;
    int has_header = 0;
    QwBBox bbox;
    int has_bbox = 0;
    double confidence = 0.0;
    int has_confidence = 0;
    const char *cells_start = NULL;
    const char *object_end = NULL;
    char key[QW_JSON_KEY_BUFFER];
    size_t key_length = 0;
    int first = 1;
    int status;

    memset(&bbox, 0, sizeof(bbox));
    if (qw_json_object_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_object_member(p, &first, key, sizeof(key),
                                           &key_length)) == 1) {
        if (qw_json_key_is(key, key_length, "rows")) {
            if (qw_json_read_size(p, &rows) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "columns")) {
            if (qw_json_read_size(p, &columns) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "header")) {
            int has_value = 0;
            int value = 0;
            if (qw_json_opt_bool(p, &value, &has_value) != 0) {
                return -1;
            }
            if (has_value) {
                has_header = value;
            }
        } else if (qw_json_key_is(key, key_length, "bbox")) {
            if (qw_json_opt_bbox(p, &bbox, &has_bbox) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "confidence")) {
            if (qw_json_opt_double(p, &confidence, &has_confidence) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "cells")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null) {
                cells_start = p->cur;
                if (qw_json_skip_value(p) != 0) {
                    return -1;
                }
            }
        } else {
            if (qw_json_skip_value(p) != 0) {
                return -1;
            }
        }
    }
    if (status < 0) {
        return -1;
    }
    object_end = p->cur;
    if (rows > QW_JSON_MAX_ELEMENTS || columns > QW_JSON_MAX_ELEMENTS ||
        (columns != 0u && rows > QW_JSON_MAX_ELEMENTS / columns)) {
        qw_json_fail_limit(p, "json/resource_limit",
                           "table dimensions exceed the parser limit");
        return -1;
    }
    if (flow_owner != NULL) {
        int init_status =
            qw_block_init_table(flow_owner, rows, columns, has_header);
        if (init_status == QW_STATUS_ERR_OUT_OF_MEMORY) {
            qw_json_fail_oom(p);
            return -1;
        }
        if (init_status == QW_STATUS_ERR_RESOURCE_LIMIT) {
            qw_json_fail_limit(p, "json/resource_limit",
                               "table dimensions exceed the parser limit");
            return -1;
        }
        if (init_status != QW_STATUS_OK) {
            qw_json_fail(p, QW_STATUS_ERR_INTERNAL, "json/internal",
                         "cannot initialize a table");
            return -1;
        }
        table = &flow_owner->table;
    } else {
        size_t cell_count = 0;
        size_t i;
        memset(table, 0, sizeof(*table));
        table->row_count = rows;
        table->column_count = columns;
        if (rows > 0u && columns > 0u) {
            cell_count = rows * columns;
            if (cell_count > SIZE_MAX / sizeof(QwCell)) {
                qw_json_fail_limit(p, "json/resource_limit",
                                   "table dimensions exceed the parser limit");
                return -1;
            }
            table->cells = (QwCell *)qw_arena_zalloc(
                p->arena, cell_count * sizeof(QwCell), sizeof(void *));
            if (table->cells == NULL) {
                qw_json_fail_oom(p);
                return -1;
            }
            for (i = 0; i < cell_count; i++) {
                table->cells[i].row = i / columns;
                table->cells[i].column = i % columns;
                table->cells[i].row_span = 1;
                table->cells[i].column_span = 1;
            }
            table->cell_count = cell_count;
        }
    }
    table->has_header = has_header ? 1 : 0;
    table->bbox = bbox;
    table->has_bbox = has_bbox;
    table->confidence = confidence;
    table->has_confidence = has_confidence;
    if (cells_start != NULL) {
        p->cur = cells_start;
        if (qw_json_parse_table_cells(p, table, flow_owner) != 0) {
            return -1;
        }
        p->cur = object_end;
    }
    return 0;
}

/* --------------------------------------------------------- schema: flow -- */

static int qw_json_parse_list(QwJsonParser *p, QwListInfo *list) {
    char key[QW_JSON_KEY_BUFFER];
    size_t key_length = 0;
    int first = 1;
    int status;

    if (qw_json_object_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_object_member(p, &first, key, sizeof(key),
                                           &key_length)) == 1) {
        if (qw_json_key_is(key, key_length, "kind")) {
            int index = 0;
            if (qw_json_read_enum_index(p, qw_json_list_kind_names,
                                        QW_JSON_NAME_COUNT(
                                            qw_json_list_kind_names),
                                        &index) != 0) {
                return -1;
            }
            list->kind = (QwListKind)index;
        } else if (qw_json_key_is(key, key_length, "level")) {
            if (qw_json_read_int(p, &list->level) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "marker")) {
            if (qw_json_opt_string(p, &list->marker) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "ordinal")) {
            if (qw_json_read_size(p, &list->ordinal) != 0) {
                return -1;
            }
        } else {
            if (qw_json_skip_value(p) != 0) {
                return -1;
            }
        }
    }
    return status < 0 ? -1 : 0;
}

/* Scans the object at the cursor for its "type" member and rewinds. */
static int qw_json_scan_type(QwJsonParser *p, char *type, size_t capacity,
                             size_t *type_length) {
    const char *resume;
    char key[QW_JSON_KEY_BUFFER];
    size_t key_length = 0;
    int first = 1;
    int status;

    if (type != NULL && capacity > 0u) {
        type[0] = '\0';
    }
    *type_length = 0;
    qw_json_skip_ws(p);
    if (p->cur >= p->end || *p->cur != '{') {
        qw_json_fail_syntax(p, "expected an object");
        return -1;
    }
    resume = p->cur;
    if (qw_json_object_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_object_member(p, &first, key, sizeof(key),
                                           &key_length)) == 1) {
        if (qw_json_key_is(key, key_length, "type")) {
            if (qw_json_scan_string(p, type, capacity, type_length) != 0) {
                return -1;
            }
        } else {
            if (qw_json_skip_value(p) != 0) {
                return -1;
            }
        }
    }
    if (status < 0) {
        return -1;
    }
    p->cur = resume;
    return 0;
}

static int qw_json_parse_block_runs(QwJsonParser *p, QwBlock *block) {
    int first = 1;
    int status;

    if (qw_json_array_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_array_next(p, &first)) == 1) {
        QwRun *run = qw_block_add_run(block);
        if (run == NULL) {
            qw_json_fail_oom(p);
            return -1;
        }
        if (qw_json_parse_run(p, run) != 0) {
            return -1;
        }
    }
    return status < 0 ? -1 : 0;
}

static int qw_json_parse_block(QwJsonParser *p, QwSection *section) {
    QwBlockKind kind;
    QwBlock *block;
    QwImage figure_image;
    int has_figure = 0;
    const char *caption = NULL;
    char type[32];
    size_t type_length = 0;
    char key[QW_JSON_KEY_BUFFER];
    size_t key_length = 0;
    int first = 1;
    int status;
    int index = 0;

    memset(&figure_image, 0, sizeof(figure_image));
    if (qw_json_scan_type(p, type, sizeof(type), &type_length) != 0) {
        return -1;
    }
    index = qw_json_name_index(type, type_length, qw_json_block_kind_names,
                               QW_JSON_NAME_COUNT(qw_json_block_kind_names));
    if (index < 0) {
        qw_json_fail_syntax(p, "unknown flow block type");
        return -1;
    }
    kind = (QwBlockKind)index;
    block = qw_flow_section_add_block(section, kind);
    if (block == NULL) {
        qw_json_fail_oom(p);
        return -1;
    }
    if (qw_json_object_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_object_member(p, &first, key, sizeof(key),
                                           &key_length)) == 1) {
        if (qw_json_key_is(key, key_length, "id")) {
            const char *text = NULL;
            if (qw_json_opt_string(p, &text) != 0) {
                return -1;
            }
            if (text != NULL) {
                block->id = text;
            }
        } else if (qw_json_key_is(key, key_length, "type")) {
            if (qw_json_skip_value(p) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "level")) {
            if (qw_json_read_int(p, &block->heading_level) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "list")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null && qw_json_parse_list(p, &block->list) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "language")) {
            if (qw_json_opt_string(p, &block->language) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "runs")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null && qw_json_parse_block_runs(p, block) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "table")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null &&
                qw_json_parse_table(p, &block->table, block) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "figure")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null) {
                if (qw_json_parse_image(p, &figure_image) != 0) {
                    return -1;
                }
                has_figure = 1;
            }
        } else if (qw_json_key_is(key, key_length, "caption")) {
            if (qw_json_opt_string(p, &caption) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "bbox")) {
            if (qw_json_opt_bbox(p, &block->bbox, &block->has_bbox) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "confidence")) {
            if (qw_json_opt_double(p, &block->confidence,
                                   &block->has_confidence) != 0) {
                return -1;
            }
        } else {
            if (qw_json_skip_value(p) != 0) {
                return -1;
            }
        }
    }
    if (status < 0) {
        return -1;
    }
    if (has_figure || caption != NULL) {
        if (qw_block_set_figure(block, &figure_image, caption) != QW_STATUS_OK) {
            qw_json_fail_oom(p);
            return -1;
        }
    }
    return 0;
}

static int qw_json_parse_blocks(QwJsonParser *p, QwSection *section) {
    int first = 1;
    int status;

    if (qw_json_array_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_array_next(p, &first)) == 1) {
        if (qw_json_parse_block(p, section) != 0) {
            return -1;
        }
    }
    return status < 0 ? -1 : 0;
}

static int qw_json_parse_section(QwJsonParser *p, QwDocumentBuilder *builder) {
    QwSection *section = qw_builder_add_flow_section(builder);
    char key[QW_JSON_KEY_BUFFER];
    size_t key_length = 0;
    int first = 1;
    int status;

    if (section == NULL) {
        qw_json_fail_oom(p);
        return -1;
    }
    if (qw_json_object_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_object_member(p, &first, key, sizeof(key),
                                           &key_length)) == 1) {
        if (qw_json_key_is(key, key_length, "id")) {
            const char *text = NULL;
            if (qw_json_opt_string(p, &text) != 0) {
                return -1;
            }
            if (text != NULL) {
                section->id = text;
            }
        } else if (qw_json_key_is(key, key_length, "blocks")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null && qw_json_parse_blocks(p, section) != 0) {
                return -1;
            }
        } else {
            if (qw_json_skip_value(p) != 0) {
                return -1;
            }
        }
    }
    return status < 0 ? -1 : 0;
}

static int qw_json_parse_flow(QwJsonParser *p, QwDocumentBuilder *builder) {
    char key[QW_JSON_KEY_BUFFER];
    size_t key_length = 0;
    int first = 1;
    int status;

    if (qw_json_object_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_object_member(p, &first, key, sizeof(key),
                                           &key_length)) == 1) {
        if (qw_json_key_is(key, key_length, "sections")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null) {
                int array_first = 1;
                int array_status;
                if (qw_json_array_begin(p) != 0) {
                    return -1;
                }
                while ((array_status = qw_json_array_next(p, &array_first)) ==
                       1) {
                    if (qw_json_parse_section(p, builder) != 0) {
                        return -1;
                    }
                }
                if (array_status < 0) {
                    return -1;
                }
            }
        } else {
            if (qw_json_skip_value(p) != 0) {
                return -1;
            }
        }
    }
    return status < 0 ? -1 : 0;
}

/* -------------------------------------------------------- schema: fixed -- */

static int qw_json_parse_fixed_text_runs(QwJsonParser *p,
                                         QwFixedBlock *block) {
    int first = 1;
    int status;

    if (qw_json_array_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_array_next(p, &first)) == 1) {
        QwFixedTextRun *run = qw_fixed_block_add_text_run(block);
        char key[QW_JSON_KEY_BUFFER];
        size_t key_length = 0;
        int run_first = 1;
        int run_status;
        if (run == NULL) {
            qw_json_fail_oom(p);
            return -1;
        }
        if (qw_json_object_begin(p) != 0) {
            return -1;
        }
        while ((run_status = qw_json_object_member(
                    p, &run_first, key, sizeof(key), &key_length)) == 1) {
            if (qw_json_key_is(key, key_length, "text")) {
                if (qw_json_opt_string(p, &run->text) != 0) {
                    return -1;
                }
            } else if (qw_json_key_is(key, key_length, "bbox")) {
                int has_value = 0;
                if (qw_json_opt_bbox(p, &run->bbox, &has_value) != 0) {
                    return -1;
                }
            } else if (qw_json_key_is(key, key_length, "font_name")) {
                if (qw_json_opt_string(p, &run->font_name) != 0) {
                    return -1;
                }
            } else if (qw_json_key_is(key, key_length, "font_size")) {
                int has_value = 0;
                if (qw_json_opt_double(p, &run->font_size, &has_value) != 0) {
                    return -1;
                }
            } else if (qw_json_key_is(key, key_length, "color")) {
                int has_value = 0;
                if (qw_json_opt_color(p, &run->color, &has_value) != 0) {
                    return -1;
                }
            } else if (qw_json_key_is(key, key_length, "transform")) {
                int is_null = qw_json_try_null(p);
                if (is_null < 0) {
                    return -1;
                }
                if (!is_null) {
                    if (qw_json_read_matrix(p, &run->transform) != 0) {
                        return -1;
                    }
                    run->has_transform = 1;
                }
            } else {
                if (qw_json_skip_value(p) != 0) {
                    return -1;
                }
            }
        }
        if (run_status < 0) {
            return -1;
        }
    }
    return status < 0 ? -1 : 0;
}

static int qw_json_parse_fixed_block(QwJsonParser *p, QwFixedPage *page) {
    QwFixedBlockKind kind;
    QwFixedBlock *block;
    char type[32];
    size_t type_length = 0;
    char key[QW_JSON_KEY_BUFFER];
    size_t key_length = 0;
    int first = 1;
    int status;
    int index = 0;

    if (qw_json_scan_type(p, type, sizeof(type), &type_length) != 0) {
        return -1;
    }
    index = qw_json_name_index(type, type_length, qw_json_fixed_kind_names,
                               QW_JSON_NAME_COUNT(qw_json_fixed_kind_names));
    if (index < 0) {
        qw_json_fail_syntax(p, "unknown fixed block type");
        return -1;
    }
    kind = (QwFixedBlockKind)index;
    block = qw_fixed_page_add_block(page, kind);
    if (block == NULL) {
        qw_json_fail_oom(p);
        return -1;
    }
    if (qw_json_object_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_object_member(p, &first, key, sizeof(key),
                                           &key_length)) == 1) {
        if (qw_json_key_is(key, key_length, "id")) {
            const char *text = NULL;
            if (qw_json_opt_string(p, &text) != 0) {
                return -1;
            }
            if (text != NULL) {
                block->id = text;
            }
        } else if (qw_json_key_is(key, key_length, "type")) {
            if (qw_json_skip_value(p) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "bbox")) {
            int has_value = 0;
            if (qw_json_opt_bbox(p, &block->bbox, &has_value) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "layer")) {
            int has_value = 0;
            if (qw_json_opt_int(p, &block->layer, &has_value) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "text_runs")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null &&
                qw_json_parse_fixed_text_runs(p, block) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "image")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null && qw_json_parse_image(p, &block->image) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "table")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null) {
                if (qw_json_parse_table(p, &block->table, NULL) != 0) {
                    return -1;
                }
                block->has_table = 1;
            }
        } else if (qw_json_key_is(key, key_length, "path")) {
            if (qw_json_opt_string(p, &block->path_data) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "stroke_color")) {
            int has_value = 0;
            if (qw_json_opt_color(p, &block->stroke_color, &has_value) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "fill_color")) {
            int has_value = 0;
            if (qw_json_opt_color(p, &block->fill_color, &has_value) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "line_width")) {
            int has_value = 0;
            if (qw_json_opt_double(p, &block->line_width, &has_value) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "confidence")) {
            if (qw_json_opt_double(p, &block->confidence,
                                   &block->has_confidence) != 0) {
                return -1;
            }
        } else {
            if (qw_json_skip_value(p) != 0) {
                return -1;
            }
        }
    }
    return status < 0 ? -1 : 0;
}

static int qw_json_parse_page_blocks(QwJsonParser *p, QwFixedPage *page) {
    int first = 1;
    int status;

    if (qw_json_array_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_array_next(p, &first)) == 1) {
        if (qw_json_parse_fixed_block(p, page) != 0) {
            return -1;
        }
    }
    return status < 0 ? -1 : 0;
}

static int qw_json_parse_reading_order(QwJsonParser *p, QwFixedPage *page,
                                       double confidence,
                                       int has_confidence) {
    size_t *order = NULL;
    size_t count = 0;
    size_t capacity = 0;
    int first = 1;
    int status;

    if (qw_json_array_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_array_next(p, &first)) == 1) {
        size_t value = 0;
        if (qw_json_read_size(p, &value) != 0) {
            return -1;
        }
        if (qw_grow_array(p->arena, (void **)&order, &capacity, sizeof(size_t),
                          count + 1u) != QW_STATUS_OK) {
            qw_json_fail_oom(p);
            return -1;
        }
        order[count] = value;
        count++;
    }
    if (status < 0) {
        return -1;
    }
    if (qw_fixed_page_set_reading_order(page, order, count, confidence,
                                        has_confidence) != QW_STATUS_OK) {
        qw_json_fail_oom(p);
        return -1;
    }
    return 0;
}

static int qw_json_parse_page(QwJsonParser *p, QwDocumentBuilder *builder) {
    size_t index = 0;
    double width = 0.0;
    double height = 0.0;
    int rotation = 0;
    int has_index = 0;
    const char *blocks_start = NULL;
    const char *order_start = NULL;
    const char *object_end = NULL;
    double order_confidence = 0.0;
    int has_order_confidence = 0;
    QwFixedPage *page;
    char key[QW_JSON_KEY_BUFFER];
    size_t key_length = 0;
    int first = 1;
    int status;

    if (qw_json_object_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_object_member(p, &first, key, sizeof(key),
                                           &key_length)) == 1) {
        if (qw_json_key_is(key, key_length, "index")) {
            if (qw_json_opt_size(p, &index, &has_index) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "width")) {
            int has_value = 0;
            if (qw_json_opt_double(p, &width, &has_value) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "height")) {
            int has_value = 0;
            if (qw_json_opt_double(p, &height, &has_value) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "rotation")) {
            int has_value = 0;
            if (qw_json_opt_int(p, &rotation, &has_value) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "blocks")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null) {
                blocks_start = p->cur;
                if (qw_json_skip_value(p) != 0) {
                    return -1;
                }
            }
        } else if (qw_json_key_is(key, key_length, "reading_order")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null) {
                order_start = p->cur;
                if (qw_json_skip_value(p) != 0) {
                    return -1;
                }
            }
        } else if (qw_json_key_is(key, key_length,
                                  "reading_order_confidence")) {
            if (qw_json_opt_double(p, &order_confidence,
                                   &has_order_confidence) != 0) {
                return -1;
            }
        } else {
            if (qw_json_skip_value(p) != 0) {
                return -1;
            }
        }
    }
    if (status < 0) {
        return -1;
    }
    object_end = p->cur;
    page = qw_builder_add_fixed_page(builder, width, height, rotation);
    if (page == NULL) {
        qw_json_fail_oom(p);
        return -1;
    }
    if (has_index) {
        page->index = index;
    }
    if (blocks_start != NULL) {
        p->cur = blocks_start;
        if (qw_json_parse_page_blocks(p, page) != 0) {
            return -1;
        }
    }
    if (order_start != NULL) {
        p->cur = order_start;
        if (qw_json_parse_reading_order(p, page, order_confidence,
                                        has_order_confidence) != 0) {
            return -1;
        }
    }
    p->cur = object_end;
    return 0;
}

static int qw_json_parse_fixed(QwJsonParser *p, QwDocumentBuilder *builder) {
    char key[QW_JSON_KEY_BUFFER];
    size_t key_length = 0;
    int first = 1;
    int status;

    if (qw_json_object_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_object_member(p, &first, key, sizeof(key),
                                           &key_length)) == 1) {
        if (qw_json_key_is(key, key_length, "pages")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null) {
                int array_first = 1;
                int array_status;
                if (qw_json_array_begin(p) != 0) {
                    return -1;
                }
                while ((array_status = qw_json_array_next(p, &array_first)) ==
                       1) {
                    if (qw_json_parse_page(p, builder) != 0) {
                        return -1;
                    }
                }
                if (array_status < 0) {
                    return -1;
                }
            }
        } else {
            if (qw_json_skip_value(p) != 0) {
                return -1;
            }
        }
    }
    return status < 0 ? -1 : 0;
}

/* ------------------------------------------------- schema: presentation --- */

static int qw_json_parse_shape_runs(QwJsonParser *p, QwShape *shape) {
    int first = 1;
    int status;

    if (qw_json_array_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_array_next(p, &first)) == 1) {
        QwRun *run = qw_shape_add_run(shape);
        if (run == NULL) {
            qw_json_fail_oom(p);
            return -1;
        }
        if (qw_json_parse_run(p, run) != 0) {
            return -1;
        }
    }
    return status < 0 ? -1 : 0;
}

static int qw_json_parse_shape(QwJsonParser *p, QwSlide *slide) {
    QwShapeKind kind;
    QwShape *shape;
    char type[32];
    size_t type_length = 0;
    char key[QW_JSON_KEY_BUFFER];
    size_t key_length = 0;
    int first = 1;
    int status;
    int index = 0;

    if (qw_json_scan_type(p, type, sizeof(type), &type_length) != 0) {
        return -1;
    }
    index = qw_json_name_index(type, type_length, qw_json_shape_kind_names,
                               QW_JSON_NAME_COUNT(qw_json_shape_kind_names));
    if (index < 0) {
        qw_json_fail_syntax(p, "unknown shape type");
        return -1;
    }
    kind = (QwShapeKind)index;
    shape = qw_slide_add_shape(slide, kind);
    if (shape == NULL) {
        qw_json_fail_oom(p);
        return -1;
    }
    if (qw_json_object_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_object_member(p, &first, key, sizeof(key),
                                           &key_length)) == 1) {
        if (qw_json_key_is(key, key_length, "id")) {
            const char *text = NULL;
            if (qw_json_opt_string(p, &text) != 0) {
                return -1;
            }
            if (text != NULL) {
                shape->id = text;
            }
        } else if (qw_json_key_is(key, key_length, "type")) {
            if (qw_json_skip_value(p) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "name")) {
            if (qw_json_opt_string(p, &shape->name) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "bbox")) {
            if (qw_json_opt_bbox(p, &shape->bbox, &shape->has_bbox) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "z_order")) {
            int has_value = 0;
            if (qw_json_opt_int(p, &shape->z_order, &has_value) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "runs")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null && qw_json_parse_shape_runs(p, shape) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "image")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null && qw_json_parse_image(p, &shape->image) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "table")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null) {
                if (qw_json_parse_table(p, &shape->table, NULL) != 0) {
                    return -1;
                }
                shape->has_table = 1;
            }
        } else if (qw_json_key_is(key, key_length, "chart_kind")) {
            if (qw_json_opt_string(p, &shape->chart_kind) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "chart_title")) {
            if (qw_json_opt_string(p, &shape->chart_title) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "path")) {
            if (qw_json_opt_string(p, &shape->path_data) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "fill_color")) {
            int has_value = 0;
            if (qw_json_opt_color(p, &shape->fill_color, &has_value) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "stroke_color")) {
            int has_value = 0;
            if (qw_json_opt_color(p, &shape->stroke_color, &has_value) != 0) {
                return -1;
            }
        } else {
            if (qw_json_skip_value(p) != 0) {
                return -1;
            }
        }
    }
    return status < 0 ? -1 : 0;
}

static int qw_json_parse_slide_shapes(QwJsonParser *p, QwSlide *slide) {
    int first = 1;
    int status;

    if (qw_json_array_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_array_next(p, &first)) == 1) {
        if (qw_json_parse_shape(p, slide) != 0) {
            return -1;
        }
    }
    return status < 0 ? -1 : 0;
}

static int qw_json_parse_slide(QwJsonParser *p, QwDocumentBuilder *builder) {
    size_t index = 0;
    double width = 0.0;
    double height = 0.0;
    int has_index = 0;
    const char *notes = NULL;
    const char *shapes_start = NULL;
    const char *object_end = NULL;
    QwSlide *slide;
    char key[QW_JSON_KEY_BUFFER];
    size_t key_length = 0;
    int first = 1;
    int status;

    if (qw_json_object_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_object_member(p, &first, key, sizeof(key),
                                           &key_length)) == 1) {
        if (qw_json_key_is(key, key_length, "index")) {
            if (qw_json_opt_size(p, &index, &has_index) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "width")) {
            int has_value = 0;
            if (qw_json_opt_double(p, &width, &has_value) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "height")) {
            int has_value = 0;
            if (qw_json_opt_double(p, &height, &has_value) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "notes")) {
            if (qw_json_opt_string(p, &notes) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "shapes")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null) {
                shapes_start = p->cur;
                if (qw_json_skip_value(p) != 0) {
                    return -1;
                }
            }
        } else {
            if (qw_json_skip_value(p) != 0) {
                return -1;
            }
        }
    }
    if (status < 0) {
        return -1;
    }
    object_end = p->cur;
    slide = qw_builder_add_slide(builder, width, height);
    if (slide == NULL) {
        qw_json_fail_oom(p);
        return -1;
    }
    if (has_index) {
        slide->index = index;
    }
    slide->notes = notes;
    if (shapes_start != NULL) {
        p->cur = shapes_start;
        if (qw_json_parse_slide_shapes(p, slide) != 0) {
            return -1;
        }
    }
    p->cur = object_end;
    return 0;
}

static int qw_json_parse_presentation(QwJsonParser *p,
                                      QwDocumentBuilder *builder) {
    char key[QW_JSON_KEY_BUFFER];
    size_t key_length = 0;
    int first = 1;
    int status;

    if (qw_json_object_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_object_member(p, &first, key, sizeof(key),
                                           &key_length)) == 1) {
        if (qw_json_key_is(key, key_length, "slides")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null) {
                int array_first = 1;
                int array_status;
                if (qw_json_array_begin(p) != 0) {
                    return -1;
                }
                while ((array_status = qw_json_array_next(p, &array_first)) ==
                       1) {
                    if (qw_json_parse_slide(p, builder) != 0) {
                        return -1;
                    }
                }
                if (array_status < 0) {
                    return -1;
                }
            }
        } else {
            if (qw_json_skip_value(p) != 0) {
                return -1;
            }
        }
    }
    return status < 0 ? -1 : 0;
}

/* -------------------------------------------------------- schema: sheet -- */

static int qw_json_parse_cell_style(QwJsonParser *p, QwCellStyle *style) {
    char key[QW_JSON_KEY_BUFFER];
    size_t key_length = 0;
    int first = 1;
    int status;

    if (qw_json_object_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_object_member(p, &first, key, sizeof(key),
                                           &key_length)) == 1) {
        if (qw_json_key_is(key, key_length, "number_format")) {
            if (qw_json_opt_string(p, &style->number_format) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "bold")) {
            int has_value = 0;
            int value = 0;
            if (qw_json_opt_bool(p, &value, &has_value) != 0) {
                return -1;
            }
            if (has_value) {
                style->bold = value;
            }
        } else if (qw_json_key_is(key, key_length, "italic")) {
            int has_value = 0;
            int value = 0;
            if (qw_json_opt_bool(p, &value, &has_value) != 0) {
                return -1;
            }
            if (has_value) {
                style->italic = value;
            }
        } else if (qw_json_key_is(key, key_length, "font_color")) {
            int has_value = 0;
            if (qw_json_opt_color(p, &style->font_color, &has_value) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "fill_color")) {
            int has_value = 0;
            if (qw_json_opt_color(p, &style->fill_color, &has_value) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "alignment")) {
            int index = 0;
            if (qw_json_read_enum_index(p, qw_json_alignment_names,
                                        QW_JSON_NAME_COUNT(
                                            qw_json_alignment_names),
                                        &index) != 0) {
                return -1;
            }
            style->alignment = index + 1;
        } else {
            if (qw_json_skip_value(p) != 0) {
                return -1;
            }
        }
    }
    return status < 0 ? -1 : 0;
}

static int qw_json_parse_sheet_cell(QwJsonParser *p, QwWorksheet *worksheet) {
    QwSheetCell cell;
    char key[QW_JSON_KEY_BUFFER];
    size_t key_length = 0;
    int first = 1;
    int status;

    memset(&cell, 0, sizeof(cell));
    cell.row_span = 1;
    cell.column_span = 1;
    if (qw_json_object_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_object_member(p, &first, key, sizeof(key),
                                           &key_length)) == 1) {
        if (qw_json_key_is(key, key_length, "row")) {
            if (qw_json_read_size(p, &cell.row) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "column")) {
            if (qw_json_read_size(p, &cell.column) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "kind")) {
            int index = 0;
            if (qw_json_read_enum_index(p, qw_json_sheet_kind_names,
                                        QW_JSON_NAME_COUNT(
                                            qw_json_sheet_kind_names),
                                        &index) != 0) {
                return -1;
            }
            cell.kind = (QwSheetValueKind)index;
        } else if (qw_json_key_is(key, key_length, "text")) {
            if (qw_json_opt_string(p, &cell.text) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "number")) {
            int has_value = 0;
            if (qw_json_opt_double(p, &cell.number, &has_value) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "boolean")) {
            int has_value = 0;
            int value = 0;
            if (qw_json_opt_bool(p, &value, &has_value) != 0) {
                return -1;
            }
            if (has_value) {
                cell.boolean = value;
            }
        } else if (qw_json_key_is(key, key_length, "formula")) {
            if (qw_json_opt_string(p, &cell.formula) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "row_span")) {
            if (qw_json_read_size(p, &cell.row_span) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "column_span")) {
            if (qw_json_read_size(p, &cell.column_span) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "style")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null && qw_json_parse_cell_style(p, &cell.style) != 0) {
                return -1;
            }
        } else {
            if (qw_json_skip_value(p) != 0) {
                return -1;
            }
        }
    }
    if (status < 0) {
        return -1;
    }
    {
        QwSheetCell *target =
            qw_worksheet_add_cell(worksheet, cell.row, cell.column);
        if (target == NULL) {
            qw_json_fail_oom(p);
            return -1;
        }
        *target = cell;
    }
    return 0;
}

static int qw_json_parse_worksheet(QwJsonParser *p,
                                   QwDocumentBuilder *builder) {
    const char *name = NULL;
    size_t rows = 0;
    size_t columns = 0;
    int has_rows = 0;
    int has_columns = 0;
    const char *cells_start = NULL;
    const char *merges_start = NULL;
    const char *object_end = NULL;
    QwWorksheet *worksheet;
    char key[QW_JSON_KEY_BUFFER];
    size_t key_length = 0;
    int first = 1;
    int status;

    if (qw_json_object_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_object_member(p, &first, key, sizeof(key),
                                           &key_length)) == 1) {
        if (qw_json_key_is(key, key_length, "name")) {
            if (qw_json_opt_string(p, &name) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "rows")) {
            if (qw_json_opt_size(p, &rows, &has_rows) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "columns")) {
            if (qw_json_opt_size(p, &columns, &has_columns) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "cells")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null) {
                cells_start = p->cur;
                if (qw_json_skip_value(p) != 0) {
                    return -1;
                }
            }
        } else if (qw_json_key_is(key, key_length, "merges")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null) {
                merges_start = p->cur;
                if (qw_json_skip_value(p) != 0) {
                    return -1;
                }
            }
        } else {
            if (qw_json_skip_value(p) != 0) {
                return -1;
            }
        }
    }
    if (status < 0) {
        return -1;
    }
    object_end = p->cur;
    worksheet = qw_builder_add_worksheet(builder, name);
    if (worksheet == NULL) {
        qw_json_fail_oom(p);
        return -1;
    }
    if (cells_start != NULL) {
        int array_first = 1;
        int array_status;
        p->cur = cells_start;
        if (qw_json_array_begin(p) != 0) {
            return -1;
        }
        while ((array_status = qw_json_array_next(p, &array_first)) == 1) {
            if (qw_json_parse_sheet_cell(p, worksheet) != 0) {
                return -1;
            }
        }
        if (array_status < 0) {
            return -1;
        }
    }
    if (merges_start != NULL) {
        int array_first = 1;
        int array_status;
        p->cur = merges_start;
        if (qw_json_array_begin(p) != 0) {
            return -1;
        }
        while ((array_status = qw_json_array_next(p, &array_first)) == 1) {
            size_t values[4] = {0, 0, 0, 0};
            size_t index = 0;
            int range_first = 1;
            int range_status;
            QwCellRange range;
            if (qw_json_array_begin(p) != 0) {
                return -1;
            }
            while ((range_status = qw_json_array_next(p, &range_first)) == 1) {
                if (index >= 4u) {
                    qw_json_fail_syntax(p,
                                        "cell merge range has too many elements");
                    return -1;
                }
                if (qw_json_read_size(p, &values[index]) != 0) {
                    return -1;
                }
                index++;
            }
            if (range_status < 0) {
                return -1;
            }
            if (index != 4u) {
                qw_json_fail_syntax(p,
                                    "cell merge range needs four elements");
                return -1;
            }
            range.first_row = values[0];
            range.last_row = values[1];
            range.first_column = values[2];
            range.last_column = values[3];
            if (qw_worksheet_add_merge(worksheet, range) != QW_STATUS_OK) {
                qw_json_fail_oom(p);
                return -1;
            }
        }
        if (array_status < 0) {
            return -1;
        }
    }
    if (has_rows) {
        worksheet->row_count = rows;
    }
    if (has_columns) {
        worksheet->column_count = columns;
    }
    p->cur = object_end;
    return 0;
}

static int qw_json_parse_sheet(QwJsonParser *p, QwDocumentBuilder *builder) {
    char key[QW_JSON_KEY_BUFFER];
    size_t key_length = 0;
    int first = 1;
    int status;

    if (qw_json_object_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_object_member(p, &first, key, sizeof(key),
                                           &key_length)) == 1) {
        if (qw_json_key_is(key, key_length, "worksheets")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null) {
                int array_first = 1;
                int array_status;
                if (qw_json_array_begin(p) != 0) {
                    return -1;
                }
                while ((array_status = qw_json_array_next(p, &array_first)) ==
                       1) {
                    if (qw_json_parse_worksheet(p, builder) != 0) {
                        return -1;
                    }
                }
                if (array_status < 0) {
                    return -1;
                }
            }
        } else {
            if (qw_json_skip_value(p) != 0) {
                return -1;
            }
        }
    }
    return status < 0 ? -1 : 0;
}

/* ------------------------------------------- schema: links and proofs ---- */

static int qw_json_parse_link(QwJsonParser *p, QwDocumentBuilder *builder) {
    QwLink link;
    int has_kind = 0;
    char key[QW_JSON_KEY_BUFFER];
    size_t key_length = 0;
    int first = 1;
    int status;

    memset(&link, 0, sizeof(link));
    if (qw_json_object_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_object_member(p, &first, key, sizeof(key),
                                           &key_length)) == 1) {
        if (qw_json_key_is(key, key_length, "kind")) {
            int index = 0;
            if (qw_json_read_enum_index(p, qw_json_link_kind_names,
                                        QW_JSON_NAME_COUNT(
                                            qw_json_link_kind_names),
                                        &index) != 0) {
                return -1;
            }
            link.kind = (QwLinkKind)index;
            has_kind = 1;
        } else if (qw_json_key_is(key, key_length, "flow_block_id")) {
            if (qw_json_opt_string(p, &link.flow_block_id) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "fixed_page")) {
            if (qw_json_opt_size(p, &link.fixed_page,
                                 &link.has_fixed_page) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "slide_index")) {
            if (qw_json_opt_size(p, &link.slide_index,
                                 &link.has_slide_index) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "bbox")) {
            if (qw_json_opt_bbox(p, &link.bbox, &link.has_bbox) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "sheet_name")) {
            if (qw_json_opt_string(p, &link.sheet_name) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "range")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null) {
                int range_first = 1;
                int range_status;
                size_t values[4] = {0, 0, 0, 0};
                size_t index = 0;
                if (qw_json_array_begin(p) != 0) {
                    return -1;
                }
                while ((range_status = qw_json_array_next(p,
                                                          &range_first)) == 1) {
                    if (index >= 4u) {
                        qw_json_fail_syntax(
                            p, "link range has too many elements");
                        return -1;
                    }
                    if (qw_json_read_size(p, &values[index]) != 0) {
                        return -1;
                    }
                    index++;
                }
                if (range_status < 0) {
                    return -1;
                }
                if (index == 4u) {
                    link.range.first_row = values[0];
                    link.range.last_row = values[1];
                    link.range.first_column = values[2];
                    link.range.last_column = values[3];
                } else {
                    qw_json_fail_syntax(p,
                                        "link range needs four elements");
                    return -1;
                }
            }
        } else {
            if (qw_json_skip_value(p) != 0) {
                return -1;
            }
        }
    }
    if (status < 0) {
        return -1;
    }
    if (!has_kind) {
        qw_json_fail_syntax(p, "link is missing its kind");
        return -1;
    }
    if (qw_document_builder_add_link(builder, &link) != QW_STATUS_OK) {
        qw_json_fail_oom(p);
        return -1;
    }
    return 0;
}

static int qw_json_parse_links(QwJsonParser *p, QwDocumentBuilder *builder) {
    int first = 1;
    int status;

    if (qw_json_array_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_array_next(p, &first)) == 1) {
        if (qw_json_parse_link(p, builder) != 0) {
            return -1;
        }
    }
    return status < 0 ? -1 : 0;
}

static int qw_json_parse_provenance_ranges(QwJsonParser *p,
                                           QwDocumentBuilder *builder) {
    int first = 1;
    int status;

    if (qw_json_array_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_array_next(p, &first)) == 1) {
        uint64_t values[2] = {0, 0};
        size_t index = 0;
        int pair_first = 1;
        int pair_status;
        if (qw_json_array_begin(p) != 0) {
            return -1;
        }
        while ((pair_status = qw_json_array_next(p, &pair_first)) == 1) {
            if (index >= 2u) {
                qw_json_fail_syntax(p,
                                    "provenance range has too many elements");
                return -1;
            }
            if (qw_json_read_u64(p, &values[index]) != 0) {
                return -1;
            }
            index++;
        }
        if (pair_status < 0) {
            return -1;
        }
        if (index != 2u) {
            qw_json_fail_syntax(p,
                                "provenance range needs two elements");
            return -1;
        }
        if (qw_document_builder_add_provenance_range(builder, values[0],
                                                     values[1]) != QW_STATUS_OK) {
            qw_json_fail_oom(p);
            return -1;
        }
    }
    return status < 0 ? -1 : 0;
}

static int qw_json_parse_provenance(QwJsonParser *p, QwDocumentBuilder *builder,
                                    const char **out_options_hash) {
    const char *reader_id = NULL;
    const char *reader_version = NULL;
    const char *options_hash = NULL;
    double confidence = 0.0;
    int has_confidence = 0;
    char key[QW_JSON_KEY_BUFFER];
    size_t key_length = 0;
    int first = 1;
    int status;

    *out_options_hash = NULL;
    if (qw_json_object_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_object_member(p, &first, key, sizeof(key),
                                           &key_length)) == 1) {
        if (qw_json_key_is(key, key_length, "reader_id")) {
            if (qw_json_opt_string(p, &reader_id) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "reader_version")) {
            if (qw_json_opt_string(p, &reader_version) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "options_hash")) {
            if (qw_json_opt_string(p, &options_hash) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "confidence")) {
            if (qw_json_opt_double(p, &confidence, &has_confidence) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "ranges")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null && qw_json_parse_provenance_ranges(p, builder) != 0) {
                return -1;
            }
        } else {
            if (qw_json_skip_value(p) != 0) {
                return -1;
            }
        }
    }
    if (status < 0) {
        return -1;
    }
    if (qw_document_builder_set_provenance(builder, reader_id, reader_version,
                                           options_hash, confidence,
                                           has_confidence) != QW_STATUS_OK) {
        qw_json_fail_oom(p);
        return -1;
    }
    *out_options_hash = options_hash;
    return 0;
}

static int qw_json_parse_warnings(QwJsonParser *p, QwDocumentBuilder *builder) {
    int first = 1;
    int status;

    if (qw_json_array_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_array_next(p, &first)) == 1) {
        const char *code = NULL;
        const char *message = NULL;
        const char *location = NULL;
        char key[QW_JSON_KEY_BUFFER];
        size_t key_length = 0;
        int item_first = 1;
        int item_status;
        if (qw_json_object_begin(p) != 0) {
            return -1;
        }
        while ((item_status = qw_json_object_member(p, &item_first, key,
                                                     sizeof(key),
                                                     &key_length)) == 1) {
            if (qw_json_key_is(key, key_length, "code")) {
                if (qw_json_opt_string(p, &code) != 0) {
                    return -1;
                }
            } else if (qw_json_key_is(key, key_length, "message")) {
                if (qw_json_opt_string(p, &message) != 0) {
                    return -1;
                }
            } else if (qw_json_key_is(key, key_length, "location")) {
                if (qw_json_opt_string(p, &location) != 0) {
                    return -1;
                }
            } else {
                if (qw_json_skip_value(p) != 0) {
                    return -1;
                }
            }
        }
        if (item_status < 0) {
            return -1;
        }
        if (qw_document_builder_add_warning(builder, code, message, location) !=
            QW_STATUS_OK) {
            qw_json_fail_oom(p);
            return -1;
        }
    }
    return status < 0 ? -1 : 0;
}

static int qw_json_parse_losses(QwJsonParser *p, QwDocumentBuilder *builder) {
    int first = 1;
    int status;

    if (qw_json_array_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_array_next(p, &first)) == 1) {
        QwLossFeature feature = QW_FEATURE_TEXT;
        QwLossSeverity severity = QW_LOSS_NONE;
        const char *detail = NULL;
        int has_feature = 0;
        int has_severity = 0;
        char key[QW_JSON_KEY_BUFFER];
        size_t key_length = 0;
        int item_first = 1;
        int item_status;
        if (qw_json_object_begin(p) != 0) {
            return -1;
        }
        while ((item_status = qw_json_object_member(p, &item_first, key,
                                                     sizeof(key),
                                                     &key_length)) == 1) {
            if (qw_json_key_is(key, key_length, "feature")) {
                int index = 0;
                if (qw_json_read_enum_index(p, qw_json_loss_feature_names,
                                            QW_JSON_NAME_COUNT(
                                                qw_json_loss_feature_names),
                                            &index) != 0) {
                    return -1;
                }
                feature = (QwLossFeature)(1u << (unsigned int)index);
                has_feature = 1;
            } else if (qw_json_key_is(key, key_length, "severity")) {
                int index = 0;
                if (qw_json_read_enum_index(p, qw_json_loss_severity_names,
                                            QW_JSON_NAME_COUNT(
                                                qw_json_loss_severity_names),
                                            &index) != 0) {
                    return -1;
                }
                severity = (QwLossSeverity)index;
                has_severity = 1;
            } else if (qw_json_key_is(key, key_length, "detail")) {
                if (qw_json_opt_string(p, &detail) != 0) {
                    return -1;
                }
            } else {
                if (qw_json_skip_value(p) != 0) {
                    return -1;
                }
            }
        }
        if (item_status < 0) {
            return -1;
        }
        if (!has_feature || !has_severity) {
            qw_json_fail_syntax(p, "loss entry is missing feature or severity");
            return -1;
        }
        if (qw_document_builder_add_loss(builder, feature, severity, detail) !=
            QW_STATUS_OK) {
            qw_json_fail_oom(p);
            return -1;
        }
    }
    return status < 0 ? -1 : 0;
}

/* ------------------------------------------------------ schema: envelope -- */

static int qw_json_parse_schema_version(QwJsonParser *p) {
    char buffer[32];
    size_t length = 0;
    int is_null = qw_json_try_null(p);

    if (is_null < 0) {
        return -1;
    }
    if (is_null) {
        return 0;
    }
    if (qw_json_scan_string(p, buffer, sizeof(buffer), &length) != 0) {
        return -1;
    }
    if (length == 0u || buffer[0] != '1') {
        qw_json_fail(p, QW_STATUS_ERR_UNSUPPORTED, "json/schema_version",
                     "only IR schema major version 1 is supported");
        return -1;
    }
    if (length > 1u && buffer[1] != '.') {
        qw_json_fail(p, QW_STATUS_ERR_UNSUPPORTED, "json/schema_version",
                     "only IR schema major version 1 is supported");
        return -1;
    }
    return 0;
}

static int qw_json_parse_source(QwJsonParser *p, QwDocumentBuilder *builder,
                                const char **out_sha256) {
    const char *format = NULL;
    uint64_t size = 0;
    const char *path = NULL;
    const char *sha256 = NULL;
    char key[QW_JSON_KEY_BUFFER];
    size_t key_length = 0;
    int first = 1;
    int status;

    *out_sha256 = NULL;
    if (qw_json_object_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_object_member(p, &first, key, sizeof(key),
                                           &key_length)) == 1) {
        if (qw_json_key_is(key, key_length, "format")) {
            if (qw_json_opt_string(p, &format) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "size")) {
            int has_value = 0;
            if (qw_json_opt_u64(p, &size, &has_value) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "path")) {
            if (qw_json_opt_string(p, &path) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "sha256")) {
            if (qw_json_opt_string(p, &sha256) != 0) {
                return -1;
            }
        } else {
            if (qw_json_skip_value(p) != 0) {
                return -1;
            }
        }
    }
    if (status < 0) {
        return -1;
    }
    if (qw_document_builder_set_source(builder, format, size, path) !=
        QW_STATUS_OK) {
        qw_json_fail(p, QW_STATUS_ERR_INTERNAL, "json/internal",
                     "cannot set the document source");
        return -1;
    }
    *out_sha256 = sha256;
    return 0;
}

static int qw_json_parse_metadata(QwJsonParser *p, QwDocumentBuilder *builder) {
    QwMetadata *metadata = qw_document_builder_metadata(builder);
    char key[QW_JSON_KEY_BUFFER];
    size_t key_length = 0;
    int first = 1;
    int status;

    if (metadata == NULL) {
        qw_json_fail_oom(p);
        return -1;
    }
    if (qw_json_object_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_object_member(p, &first, key, sizeof(key),
                                           &key_length)) == 1) {
        if (qw_json_key_is(key, key_length, "title")) {
            if (qw_json_opt_string(p, &metadata->title) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "author")) {
            if (qw_json_opt_string(p, &metadata->author) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "subject")) {
            if (qw_json_opt_string(p, &metadata->subject) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "keywords")) {
            if (qw_json_opt_string(p, &metadata->keywords) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "language")) {
            if (qw_json_opt_string(p, &metadata->language) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "creator")) {
            if (qw_json_opt_string(p, &metadata->creator) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "producer")) {
            if (qw_json_opt_string(p, &metadata->producer) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "created")) {
            if (qw_json_opt_string(p, &metadata->created) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "modified")) {
            if (qw_json_opt_string(p, &metadata->modified) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "page_count")) {
            if (qw_json_opt_size(p, &metadata->page_count,
                                 &metadata->has_page_count) != 0) {
                return -1;
            }
        } else {
            if (qw_json_skip_value(p) != 0) {
                return -1;
            }
        }
    }
    return status < 0 ? -1 : 0;
}

static int qw_json_parse_views(QwJsonParser *p, QwDocumentBuilder *builder) {
    char key[QW_JSON_KEY_BUFFER];
    size_t key_length = 0;
    int first = 1;
    int status;

    if (qw_json_object_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_object_member(p, &first, key, sizeof(key),
                                           &key_length)) == 1) {
        if (qw_json_key_is(key, key_length, "flow")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null) {
                if (qw_document_builder_enable_view(builder, QW_VIEW_FLOW) !=
                    QW_STATUS_OK) {
                    qw_json_fail_oom(p);
                    return -1;
                }
                if (qw_json_parse_flow(p, builder) != 0) {
                    return -1;
                }
            }
        } else if (qw_json_key_is(key, key_length, "fixed")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null) {
                if (qw_document_builder_enable_view(builder, QW_VIEW_FIXED) !=
                    QW_STATUS_OK) {
                    qw_json_fail_oom(p);
                    return -1;
                }
                if (qw_json_parse_fixed(p, builder) != 0) {
                    return -1;
                }
            }
        } else if (qw_json_key_is(key, key_length, "presentation")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null) {
                if (qw_document_builder_enable_view(
                        builder, QW_VIEW_PRESENTATION) != QW_STATUS_OK) {
                    qw_json_fail_oom(p);
                    return -1;
                }
                if (qw_json_parse_presentation(p, builder) != 0) {
                    return -1;
                }
            }
        } else if (qw_json_key_is(key, key_length, "sheet")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null) {
                if (qw_document_builder_enable_view(builder, QW_VIEW_SHEET) !=
                    QW_STATUS_OK) {
                    qw_json_fail_oom(p);
                    return -1;
                }
                if (qw_json_parse_sheet(p, builder) != 0) {
                    return -1;
                }
            }
        } else {
            if (qw_json_skip_value(p) != 0) {
                return -1;
            }
        }
    }
    return status < 0 ? -1 : 0;
}

static int qw_json_parse_document(QwJsonParser *p,
                                  QwDocumentBuilder *builder) {
    const char *source_sha256 = NULL;
    const char *provenance_options_hash = NULL;
    char key[QW_JSON_KEY_BUFFER];
    size_t key_length = 0;
    int first = 1;
    int status;

    if (qw_json_object_begin(p) != 0) {
        return -1;
    }
    while ((status = qw_json_object_member(p, &first, key, sizeof(key),
                                           &key_length)) == 1) {
        if (qw_json_key_is(key, key_length, "schema_version")) {
            if (qw_json_parse_schema_version(p) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "id")) {
            const char *id = NULL;
            if (qw_json_opt_string(p, &id) != 0) {
                return -1;
            }
            if (id != NULL &&
                qw_document_builder_set_id(builder, id) != QW_STATUS_OK) {
                qw_json_fail_oom(p);
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "source")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null &&
                qw_json_parse_source(p, builder, &source_sha256) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "metadata")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null && qw_json_parse_metadata(p, builder) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "views")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null && qw_json_parse_views(p, builder) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "links")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null && qw_json_parse_links(p, builder) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "provenance")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null && qw_json_parse_provenance(
                                p, builder, &provenance_options_hash) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "warnings")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null && qw_json_parse_warnings(p, builder) != 0) {
                return -1;
            }
        } else if (qw_json_key_is(key, key_length, "losses")) {
            int is_null = qw_json_try_null(p);
            if (is_null < 0) {
                return -1;
            }
            if (!is_null && qw_json_parse_losses(p, builder) != 0) {
                return -1;
            }
        } else {
            if (qw_json_skip_value(p) != 0) {
                return -1;
            }
        }
    }
    if (status < 0) {
        return -1;
    }
    /* Restores source.sha256 (there is no dedicated builder setter) and, when
     * the document has no explicit id, the fingerprint that produced it. */
    qw_document_builder_set_fingerprint(builder, source_sha256,
                                        provenance_options_hash);
    return 0;
}

/* ------------------------------------------------------------- entry ----- */

QwStatus qw_document_parse(const void *json, size_t size, QwDocument **out_document,
                      QwError *error) {
    QwJsonParser parser;
    QwDocumentBuilder *builder;
    QwDocument *document;

    if (out_document == NULL) {
        qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                     "json/invalid_argument",
                     "output document handle is null");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    *out_document = NULL;
    if (json == NULL) {
        qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT, "json/null",
                     "json input is null");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (error != NULL) {
        qw_error_clear(error);
    }
    if ((uint64_t)size > QW_JSON_MAX_INPUT_BYTES) {
        qw_error_set(error, QW_STATUS_ERR_RESOURCE_LIMIT,
                     "json/resource_limit",
                     "JSON input exceeds the parser size limit");
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }
    builder = qw_document_builder_create(error);
    if (builder == NULL) {
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    memset(&parser, 0, sizeof(parser));
    parser.begin = (const char *)json;
    parser.cur = (const char *)json;
    parser.end = (const char *)json + size;
    parser.arena = qw_document_builder_arena(builder);
    parser.error = error;
    parser.status = QW_STATUS_OK;
    if (parser.arena == NULL) {
        qw_document_builder_destroy(builder);
        qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY, "json/out_of_memory",
                     "the document builder has no arena");
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    /* Tolerate a UTF-8 BOM emitted by some tools; JSON itself starts at the
     * first non-BOM byte. */
    if ((size_t)(parser.end - parser.cur) >= 3u &&
        (unsigned char)parser.cur[0] == 0xEFu &&
        (unsigned char)parser.cur[1] == 0xBBu &&
        (unsigned char)parser.cur[2] == 0xBFu) {
        parser.cur += 3;
    }
    if (qw_json_parse_document(&parser, builder) != 0) {
        QwStatus status = parser.status;
        qw_document_builder_destroy(builder);
        *out_document = NULL;
        return (int)status;
    }
    qw_json_skip_ws(&parser);
    if (parser.cur != parser.end) {
        qw_json_fail_syntax(&parser, "unexpected trailing content after the document");
        qw_document_builder_destroy(builder);
        *out_document = NULL;
        return (int)parser.status;
    }
    document = qw_document_builder_finish(builder, error);
    if (document == NULL) {
        qw_document_builder_destroy(builder);
        *out_document = NULL;
        if (error == NULL || error->status == QW_STATUS_OK) {
            qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                         "json/out_of_memory",
                         "cannot finish the parsed document");
        }
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
    *out_document = document;
    return QW_STATUS_OK;
}
