#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "quirewise/core/flate.h"

/*
 * Zero-dependency DEFLATE decoder (RFC 1951) with an optional zlib wrapper
 * (RFC 1950).
 *
 * Design notes:
 *  - Bits are consumed LSB-first from a small accumulator; every read is
 *    guarded, so a truncated stream is detected instead of reading past the
 *    input.
 *  - Huffman trees are rebuilt per block from the canonical code lengths,
 *    exactly as described by RFC 1951 section 3.2.2. The decoder only walks
 *    at most 15 bits per symbol, so malformed data cannot loop forever.
 *  - Inflated bytes are streamed into the caller's QwBuffer by reserving
 *    bounded chunks. The configured maximum is checked before each chunk is
 *    written, which turns zip bombs into "flate/budget" errors early.
 *  - A raw DEFLATE stream is assumed when the first two bytes are not a valid
 *    zlib header. Preset dictionaries are rejected instead of guessed.
 *  - No mutable global state: the decoder is deterministic and reentrant.
 */

#define QW_FLATE_DEFAULT_MAX_OUTPUT ((size_t)64u * (size_t)1024u * (size_t)1024u)
#define QW_FLATE_CHUNK ((size_t)64u * (size_t)1024u)
#define QW_FLATE_MAX_BITS 15u
#define QW_FLATE_MAX_SYMBOLS 288u
#define QW_FLATE_LITLEN_CODES 286u
#define QW_FLATE_DIST_CODES 30u
#define QW_FLATE_END_OF_BLOCK 256u
#define QW_FLATE_ADLER_BASE 65521u

typedef enum QwFlateResult {
    QW_FLATE_OK = 0,
    QW_FLATE_TRUNCATED,
    QW_FLATE_CORRUPT,
    QW_FLATE_CHECKSUM,
    QW_FLATE_BUDGET,
    QW_FLATE_DICTIONARY,
    QW_FLATE_NO_MEMORY
} QwFlateResult;

/* ------------------------------------------------------------ bit reader -- */

typedef struct QwFlateBits {
    const uint8_t *data;
    size_t size;
    size_t position;
    uint32_t buffer;
    unsigned count;
} QwFlateBits;

static void qw_flate_bits_init(QwFlateBits *bits, const uint8_t *data,
                               size_t size) {
    bits->data = data;
    bits->size = size;
    bits->position = 0;
    bits->buffer = 0;
    bits->count = 0;
}

/* Top up the accumulator; never reads past the end of the input. */
static void qw_flate_bits_fill(QwFlateBits *bits) {
    while (bits->count <= 24u && bits->position < bits->size) {
        bits->buffer |= (uint32_t)bits->data[bits->position] << bits->count;
        bits->position++;
        bits->count += 8u;
    }
}

/* Reads `count` (at most 16) bits; returns 0 when the input ends early. */
static int qw_flate_bits_read(QwFlateBits *bits, unsigned count,
                              uint32_t *value) {
    if (count == 0u) {
        *value = 0;
        return 1;
    }
    if (bits->count < count) {
        qw_flate_bits_fill(bits);
    }
    if (bits->count < count) {
        return 0;
    }
    *value = bits->buffer & (((uint32_t)1u << count) - 1u);
    bits->buffer >>= count;
    bits->count -= count;
    return 1;
}

/*
 * Drops bits up to the next byte boundary. Whole bytes still in the
 * accumulator are handed back to the byte cursor, which the stored-block and
 * zlib trailer readers consume directly.
 */
static void qw_flate_bits_align(QwFlateBits *bits) {
    bits->position -= bits->count / 8u;
    bits->buffer = 0;
    bits->count = 0;
}

/* -------------------------------------------------------------- Huffman -- */

typedef struct QwFlateHuff {
    uint16_t count[QW_FLATE_MAX_BITS + 1u];
    uint16_t symbol[QW_FLATE_MAX_SYMBOLS];
} QwFlateHuff;

/*
 * Builds the canonical decoding tables from code lengths.
 *
 * Returns 1 on success and 0 on an invalid set. Over-subscribed codes are
 * always rejected. Incomplete codes are rejected too, matching zlib, except
 * for the single-code special case that a complete block may use.
 */
static int qw_flate_huff_build(QwFlateHuff *huff, const uint8_t *lengths,
                               unsigned symbol_count, int allow_incomplete) {
    uint16_t offsets[QW_FLATE_MAX_BITS + 1u];
    unsigned length;
    unsigned symbol;
    unsigned left;
    unsigned max;

    memset(huff, 0, sizeof(*huff));
    for (symbol = 0; symbol < symbol_count; symbol++) {
        huff->count[lengths[symbol]]++;
    }
    if (huff->count[0] == symbol_count) {
        /* An empty distance alphabet is legal while no match is coded. */
        return 1;
    }
    left = 1;
    for (length = 1; length <= QW_FLATE_MAX_BITS; length++) {
        left <<= 1;
        if (left < huff->count[length]) {
            return 0; /* over-subscribed */
        }
        left -= huff->count[length];
    }
    max = QW_FLATE_MAX_BITS;
    while (max > 0u && huff->count[max] == 0u) {
        max--;
    }
    if (left > 0u && (!allow_incomplete || max != 1u)) {
        return 0; /* incomplete */
    }
    offsets[1] = 0;
    for (length = 1; length < QW_FLATE_MAX_BITS; length++) {
        offsets[length + 1u] =
            (uint16_t)(offsets[length] + huff->count[length]);
    }
    for (symbol = 0; symbol < symbol_count; symbol++) {
        uint8_t code_length = lengths[symbol];
        if (code_length != 0u) {
            huff->symbol[offsets[code_length]++] = (uint16_t)symbol;
        }
    }
    return 1;
}

/* Decodes one symbol; walks at most QW_FLATE_MAX_BITS bits. */
static QwFlateResult qw_flate_huff_decode(QwFlateBits *bits,
                                          const QwFlateHuff *huff,
                                          uint32_t *out_symbol) {
    uint32_t code = 0;
    uint32_t first = 0;
    uint32_t offset = 0;
    unsigned length;

    for (length = 1; length <= QW_FLATE_MAX_BITS; length++) {
        uint32_t bit;
        uint32_t count;
        if (!qw_flate_bits_read(bits, 1u, &bit)) {
            return QW_FLATE_TRUNCATED;
        }
        code |= bit;
        count = huff->count[length];
        if (code - first < count) {
            *out_symbol = huff->symbol[offset + (code - first)];
            return QW_FLATE_OK;
        }
        offset += count;
        first = (first + count) << 1;
        code <<= 1;
    }
    return QW_FLATE_CORRUPT;
}

/* ---------------------------------------------------------- inflate state -- */

typedef struct QwInflateState {
    QwFlateBits bits;
    QwBuffer *out;
    size_t limit;
    size_t produced;
    size_t room_end;
    uint32_t adler_a;
    uint32_t adler_b;
    int zlib_wrapped;
} QwInflateState;

static void qw_flate_adler_update(QwInflateState *state, const uint8_t *data,
                                  size_t size) {
    uint32_t a = state->adler_a;
    uint32_t b = state->adler_b;
    size_t i;

    for (i = 0; i < size; i++) {
        a += data[i];
        if (a >= QW_FLATE_ADLER_BASE) {
            a -= QW_FLATE_ADLER_BASE;
        }
        b += a;
        if (b >= QW_FLATE_ADLER_BASE) {
            b -= QW_FLATE_ADLER_BASE;
        }
    }
    state->adler_a = a;
    state->adler_b = b;
}

/*
 * Reserves the next bounded output chunk. Returns QW_FLATE_BUDGET once the
 * configured maximum would be crossed, so memory never grows past it.
 */
static QwFlateResult qw_flate_reserve(QwInflateState *state) {
    size_t remaining;
    size_t want;

    if (state->produced >= state->limit) {
        return QW_FLATE_BUDGET;
    }
    remaining = state->limit - state->produced;
    want = remaining < QW_FLATE_CHUNK ? remaining : QW_FLATE_CHUNK;
    if (qw_buffer_reserve(state->out, want) != QW_STATUS_OK) {
        return QW_FLATE_NO_MEMORY;
    }
    state->room_end = state->out->size + want;
    return QW_FLATE_OK;
}

/* Writes one byte; the caller has already checked room and budget. */
static void qw_flate_put_byte(QwInflateState *state, uint8_t byte) {
    state->out->data[state->out->size] = byte;
    state->out->size++;
    state->produced++;
    if (state->zlib_wrapped) {
        qw_flate_adler_update(state, &byte, 1u);
    }
}

/* Copies a length/distance pair, handling overlapping copies byte-wise. */
static QwFlateResult qw_flate_copy_match(QwInflateState *state,
                                         size_t distance, size_t length) {
    size_t remaining = length;

    if (distance == 0u || distance > state->produced) {
        return QW_FLATE_CORRUPT;
    }
    if (length > state->limit - state->produced) {
        return QW_FLATE_BUDGET;
    }
    while (remaining > 0u) {
        size_t available;
        size_t take;
        size_t i;
        if (state->out->size >= state->room_end) {
            QwFlateResult result = qw_flate_reserve(state);
            if (result != QW_FLATE_OK) {
                return result;
            }
        }
        available = state->room_end - state->out->size;
        take = remaining < available ? remaining : available;
        for (i = 0; i < take; i++) {
            uint8_t byte = state->out->data[state->out->size - distance];
            qw_flate_put_byte(state, byte);
        }
        remaining -= take;
    }
    return QW_FLATE_OK;
}

/* --------------------------------------------------------- block decode --- */

/* RFC 1951 section 3.2.5 length and distance tables. */
static const uint16_t qw_flate_length_base[29] = {
    3u,   4u,   5u,   6u,   7u,   8u,   9u,   10u,  11u,  13u,
    15u,  17u,  19u,  23u,  27u,  31u,  35u,  43u,  51u,  59u,
    67u,  83u,  99u,  115u, 131u, 163u, 195u, 227u, 258u};
static const uint8_t qw_flate_length_extra[29] = {
    0u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 1u, 1u, 1u, 1u, 2u, 2u, 2u,
    2u, 3u, 3u, 3u, 3u, 4u, 4u, 4u, 4u, 5u, 5u, 5u, 5u, 0u};
static const uint16_t qw_flate_dist_base[QW_FLATE_DIST_CODES] = {
    1u,    2u,    3u,    4u,    5u,    7u,    9u,    13u,   17u,   25u,
    33u,   49u,   65u,   97u,   129u,  193u,  257u,  385u,  513u,  769u,
    1025u, 1537u, 2049u, 3073u, 4097u, 6145u, 8193u, 12289u, 16385u, 24577u};
static const uint8_t qw_flate_dist_extra[QW_FLATE_DIST_CODES] = {
    0u, 0u, 0u, 0u, 1u, 1u, 2u, 2u, 3u, 3u, 4u, 4u, 5u, 5u, 6u,
    6u, 7u, 7u, 8u, 8u, 9u, 9u, 10u, 10u, 11u, 11u, 12u, 12u, 13u, 13u};

static void qw_flate_fixed_tables(QwFlateHuff *litlen, QwFlateHuff *distance) {
    uint8_t lengths[QW_FLATE_MAX_SYMBOLS];
    unsigned symbol;

    for (symbol = 0; symbol <= 143u; symbol++) {
        lengths[symbol] = 8u;
    }
    for (; symbol <= 255u; symbol++) {
        lengths[symbol] = 9u;
    }
    for (; symbol <= 279u; symbol++) {
        lengths[symbol] = 7u;
    }
    for (; symbol <= 287u; symbol++) {
        lengths[symbol] = 8u;
    }
    (void)qw_flate_huff_build(litlen, lengths, 288u, 1);
    for (symbol = 0; symbol < 32u; symbol++) {
        lengths[symbol] = 5u;
    }
    (void)qw_flate_huff_build(distance, lengths, 32u, 1);
}

static QwFlateResult qw_flate_inflate_stored(QwInflateState *state) {
    uint32_t len;
    uint32_t nlen;
    size_t remaining;
    const uint8_t *source;

    qw_flate_bits_align(&state->bits);
    if (!qw_flate_bits_read(&state->bits, 16u, &len)) {
        return QW_FLATE_TRUNCATED;
    }
    if (!qw_flate_bits_read(&state->bits, 16u, &nlen)) {
        return QW_FLATE_TRUNCATED;
    }
    if ((len ^ nlen) != 0xFFFFu) {
        return QW_FLATE_CORRUPT;
    }
    qw_flate_bits_align(&state->bits);
    remaining = (size_t)len;
    if (state->bits.size - state->bits.position < remaining) {
        return QW_FLATE_TRUNCATED;
    }
    if (remaining > state->limit - state->produced) {
        return QW_FLATE_BUDGET;
    }
    source = state->bits.data + state->bits.position;
    while (remaining > 0u) {
        size_t available;
        size_t take;
        if (state->out->size >= state->room_end) {
            QwFlateResult result = qw_flate_reserve(state);
            if (result != QW_FLATE_OK) {
                return result;
            }
        }
        available = state->room_end - state->out->size;
        take = remaining < available ? remaining : available;
        memcpy(state->out->data + state->out->size, source, take);
        state->out->size += take;
        state->produced += take;
        if (state->zlib_wrapped) {
            qw_flate_adler_update(state, source, take);
        }
        source += take;
        remaining -= take;
    }
    state->bits.position += (size_t)len;
    return QW_FLATE_OK;
}

/* RFC 1951 section 3.2.7: code length alphabet order. */
static const uint8_t qw_flate_code_order[19] = {
    16u, 17u, 18u, 0u, 8u, 7u, 9u, 6u, 10u, 5u,
    11u, 4u, 12u, 3u, 13u, 2u, 14u, 1u, 15u};

static QwFlateResult qw_flate_read_dynamic(QwInflateState *state,
                                           QwFlateHuff *litlen,
                                           QwFlateHuff *distance) {
    uint8_t code_lengths[19];
    uint8_t lengths[QW_FLATE_LITLEN_CODES + QW_FLATE_DIST_CODES];
    QwFlateHuff code_huff;
    uint32_t value;
    uint32_t repeat;
    unsigned hlit;
    unsigned hdist;
    unsigned hclen;
    unsigned total;
    unsigned offset;
    unsigned i;

    if (!qw_flate_bits_read(&state->bits, 5u, &value)) {
        return QW_FLATE_TRUNCATED;
    }
    hlit = (unsigned)value + 257u;
    if (hlit > QW_FLATE_LITLEN_CODES) {
        return QW_FLATE_CORRUPT;
    }
    if (!qw_flate_bits_read(&state->bits, 5u, &value)) {
        return QW_FLATE_TRUNCATED;
    }
    hdist = (unsigned)value + 1u;
    if (hdist > QW_FLATE_DIST_CODES) {
        return QW_FLATE_CORRUPT;
    }
    if (!qw_flate_bits_read(&state->bits, 4u, &value)) {
        return QW_FLATE_TRUNCATED;
    }
    hclen = (unsigned)value + 4u;
    memset(code_lengths, 0, sizeof(code_lengths));
    for (i = 0; i < hclen; i++) {
        if (!qw_flate_bits_read(&state->bits, 3u, &value)) {
            return QW_FLATE_TRUNCATED;
        }
        code_lengths[qw_flate_code_order[i]] = (uint8_t)value;
    }
    if (!qw_flate_huff_build(&code_huff, code_lengths, 19u, 0)) {
        return QW_FLATE_CORRUPT;
    }

    memset(lengths, 0, sizeof(lengths));
    total = hlit + hdist;
    offset = 0;
    while (offset < total) {
        uint32_t symbol;
        QwFlateResult result = qw_flate_huff_decode(&state->bits, &code_huff,
                                                    &symbol);
        if (result != QW_FLATE_OK) {
            return result;
        }
        if (symbol < 16u) {
            lengths[offset] = (uint8_t)symbol;
            offset++;
        } else if (symbol == 16u) {
            uint8_t previous;
            if (offset == 0u) {
                return QW_FLATE_CORRUPT;
            }
            if (!qw_flate_bits_read(&state->bits, 2u, &repeat)) {
                return QW_FLATE_TRUNCATED;
            }
            repeat += 3u;
            if (repeat > total - offset) {
                return QW_FLATE_CORRUPT;
            }
            previous = lengths[offset - 1u];
            for (i = 0; i < repeat; i++) {
                lengths[offset + i] = previous;
            }
            offset += repeat;
        } else if (symbol == 17u) {
            if (!qw_flate_bits_read(&state->bits, 3u, &repeat)) {
                return QW_FLATE_TRUNCATED;
            }
            repeat += 3u;
            if (repeat > total - offset) {
                return QW_FLATE_CORRUPT;
            }
            offset += repeat;
        } else if (symbol == 18u) {
            if (!qw_flate_bits_read(&state->bits, 7u, &repeat)) {
                return QW_FLATE_TRUNCATED;
            }
            repeat += 11u;
            if (repeat > total - offset) {
                return QW_FLATE_CORRUPT;
            }
            offset += repeat;
        } else {
            return QW_FLATE_CORRUPT;
        }
    }
    if (lengths[QW_FLATE_END_OF_BLOCK] == 0u) {
        return QW_FLATE_CORRUPT;
    }
    if (!qw_flate_huff_build(litlen, lengths, hlit, 1)) {
        return QW_FLATE_CORRUPT;
    }
    if (!qw_flate_huff_build(distance, lengths + hlit, hdist, 1)) {
        return QW_FLATE_CORRUPT;
    }
    return QW_FLATE_OK;
}

static QwFlateResult qw_flate_inflate_codes(QwInflateState *state,
                                            const QwFlateHuff *litlen,
                                            const QwFlateHuff *distance) {
    for (;;) {
        QwFlateResult result;
        uint32_t symbol;

        result = qw_flate_huff_decode(&state->bits, litlen, &symbol);
        if (result != QW_FLATE_OK) {
            return result;
        }
        if (symbol < QW_FLATE_END_OF_BLOCK) {
            if (state->out->size >= state->room_end) {
                result = qw_flate_reserve(state);
                if (result != QW_FLATE_OK) {
                    return result;
                }
            }
            qw_flate_put_byte(state, (uint8_t)symbol);
        } else if (symbol == QW_FLATE_END_OF_BLOCK) {
            return QW_FLATE_OK;
        } else {
            unsigned length_code = (unsigned)(symbol - 257u);
            uint32_t dist_symbol;
            uint32_t extra;
            size_t length;
            size_t dist;

            if (length_code >= 29u) {
                return QW_FLATE_CORRUPT;
            }
            if (!qw_flate_bits_read(&state->bits,
                                    qw_flate_length_extra[length_code],
                                    &extra)) {
                return QW_FLATE_TRUNCATED;
            }
            length = (size_t)qw_flate_length_base[length_code] + (size_t)extra;
            result = qw_flate_huff_decode(&state->bits, distance, &dist_symbol);
            if (result != QW_FLATE_OK) {
                return result;
            }
            if (dist_symbol >= QW_FLATE_DIST_CODES) {
                return QW_FLATE_CORRUPT;
            }
            if (!qw_flate_bits_read(&state->bits,
                                    qw_flate_dist_extra[dist_symbol], &extra)) {
                return QW_FLATE_TRUNCATED;
            }
            dist = (size_t)qw_flate_dist_base[dist_symbol] + (size_t)extra;
            result = qw_flate_copy_match(state, dist, length);
            if (result != QW_FLATE_OK) {
                return result;
            }
        }
    }
}

static QwFlateResult qw_flate_blocks(QwInflateState *state) {
    for (;;) {
        QwFlateResult result;
        uint32_t final_block;
        uint32_t type;
        QwFlateHuff litlen;
        QwFlateHuff distance;

        if (!qw_flate_bits_read(&state->bits, 1u, &final_block)) {
            return QW_FLATE_TRUNCATED;
        }
        if (!qw_flate_bits_read(&state->bits, 2u, &type)) {
            return QW_FLATE_TRUNCATED;
        }
        switch (type) {
        case 0u:
            result = qw_flate_inflate_stored(state);
            break;
        case 1u:
            qw_flate_fixed_tables(&litlen, &distance);
            result = qw_flate_inflate_codes(state, &litlen, &distance);
            break;
        case 2u:
            result = qw_flate_read_dynamic(state, &litlen, &distance);
            if (result == QW_FLATE_OK) {
                result = qw_flate_inflate_codes(state, &litlen, &distance);
            }
            break;
        default:
            return QW_FLATE_CORRUPT;
        }
        if (result != QW_FLATE_OK) {
            return result;
        }
        if (final_block != 0u) {
            return QW_FLATE_OK;
        }
    }
}

/* Verifies the zlib Adler-32 trailer that follows the final block. */
static QwFlateResult qw_flate_check_trailer(QwInflateState *state) {
    uint32_t expected = 0;
    uint32_t actual;
    unsigned i;

    qw_flate_bits_align(&state->bits);
    for (i = 0; i < 4u; i++) {
        uint32_t byte;
        if (!qw_flate_bits_read(&state->bits, 8u, &byte)) {
            return QW_FLATE_TRUNCATED;
        }
        expected = (expected << 8) | byte;
    }
    actual = (state->adler_b << 16) | state->adler_a;
    if (expected != actual) {
        return QW_FLATE_CHECKSUM;
    }
    return QW_FLATE_OK;
}

/* ------------------------------------------------------------ reporting -- */

static int qw_flate_report(QwError *error, QwFlateResult result) {
    switch (result) {
    case QW_FLATE_OK:
        return QW_STATUS_OK;
    case QW_FLATE_TRUNCATED:
        qw_error_set(error, QW_STATUS_ERR_FORMAT, "flate/truncated",
                     "the DEFLATE stream ends before the final block");
        return QW_STATUS_ERR_FORMAT;
    case QW_FLATE_CORRUPT:
        qw_error_set(error, QW_STATUS_ERR_FORMAT, "flate/corrupt",
                     "the DEFLATE stream holds an invalid block or Huffman code");
        return QW_STATUS_ERR_FORMAT;
    case QW_FLATE_CHECKSUM:
        qw_error_set(error, QW_STATUS_ERR_FORMAT, "flate/checksum",
                     "the zlib Adler-32 does not match the inflated bytes");
        return QW_STATUS_ERR_FORMAT;
    case QW_FLATE_BUDGET:
        qw_error_set(error, QW_STATUS_ERR_RESOURCE_LIMIT, "flate/budget",
                     "the inflated output would exceed max_output");
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    case QW_FLATE_DICTIONARY:
        qw_error_set(error, QW_STATUS_ERR_UNSUPPORTED, "flate/dictionary",
                     "preset DEFLATE dictionaries are not supported");
        return QW_STATUS_ERR_UNSUPPORTED;
    case QW_FLATE_NO_MEMORY:
    default:
        qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY, "flate/out_of_memory",
                     "cannot grow the inflated output buffer");
        return QW_STATUS_ERR_OUT_OF_MEMORY;
    }
}

/* ---------------------------------------------------------------- entry -- */

QwStatus qw_inflate(const void *data, size_t size, size_t max_output, QwBuffer *out,
               QwError *error) {
    const uint8_t *bytes = (const uint8_t *)data;
    QwInflateState state;
    QwFlateResult result;
    size_t header = 0;
    int zlib_wrapped = 0;

    if (error != NULL) {
        qw_error_clear(error);
    }
    if (bytes == NULL || size == 0u || out == NULL) {
        qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                     "flate/invalid_argument",
                     "input data and an output buffer are required");
        return QW_STATUS_ERR_INVALID_ARGUMENT;
    }
    if (max_output == 0u) {
        max_output = QW_FLATE_DEFAULT_MAX_OUTPUT;
    }
    if (out->size > (size_t)-1 - max_output) {
        qw_error_set(error, QW_STATUS_ERR_RESOURCE_LIMIT, "flate/budget",
                     "the output buffer cannot grow by max_output bytes");
        return QW_STATUS_ERR_RESOURCE_LIMIT;
    }

    /*
     * RFC 1950 header: CM = 8, CINFO <= 7 and the two bytes are a multiple of
     * 31. Anything else is treated as bare DEFLATE data, which some PDF
     * producers emit instead of a zlib stream.
     */
    if (size >= 2u && (bytes[0] & 0x0Fu) == 8u &&
        ((bytes[0] >> 4) & 0x0Fu) <= 7u &&
        ((((unsigned)bytes[0] << 8) | (unsigned)bytes[1]) % 31u) == 0u) {
        if ((bytes[1] & 0x20u) != 0u) {
            return qw_flate_report(error, QW_FLATE_DICTIONARY);
        }
        zlib_wrapped = 1;
        header = 2;
    }

    memset(&state, 0, sizeof(state));
    state.out = out;
    state.limit = max_output;
    state.room_end = out->size;
    state.adler_a = 1;
    state.adler_b = 0;
    state.zlib_wrapped = zlib_wrapped;
    qw_flate_bits_init(&state.bits, bytes + header, size - header);

    result = qw_flate_blocks(&state);
    if (result == QW_FLATE_OK && zlib_wrapped) {
        result = qw_flate_check_trailer(&state);
    }
    /* Keep the QwBuffer terminator invariant even after partial writes. */
    if (out->data != NULL && out->capacity > out->size) {
        out->data[out->size] = '\0';
    }
    return qw_flate_report(error, result);
}
