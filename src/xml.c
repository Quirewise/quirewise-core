#include "quirewise/core/xml.h"

#include <stdio.h>
#include <string.h>

/*
 * Minimal XML DOM for the Office package parts.
 *
 * The reader is deliberately strict: the parts of a DOCX/ODT package are
 * machine written, so malformed markup is a real format defect rather than
 * something to repair. Every allocation comes from the caller's arena, so the
 * finished document is immutable and lives exactly as long as the arena. No
 * libxml2, no expanded general entities, no DTD validation: only the subset an
 * OOXML/ODF part needs.
 *
 * Pipeline: input bytes -> encoding detection (UTF-8, or UTF-16 with a BOM
 * converted to UTF-8) -> XML declaration check -> tokenizer over a bounded
 * element stack -> DOM of QwXmlNode.
 */

#define QW_XML_MAX_DEPTH ((size_t)128u)
#define QW_XML_MAX_NODES ((size_t)500000u)
#define QW_XML_MAX_TEXT_BYTES ((size_t)64u * 1024u * 1024u)
#define QW_XML_MAX_ENTITY_NAME ((size_t)32u)

#define QW_XML_NS_XML "http://www.w3.org/XML/1998/namespace"

/* ---------------------------------------------------------------- types --- */

struct QwXmlDoc {
    QwArena *arena;
    QwXmlNode *root;
};

typedef struct QwOfficeXmlNsDecl {
    const char *prefix; /* "" is the default namespace */
    const char *uri;
} QwOfficeXmlNsDecl;

typedef struct QwOfficeXmlFrame {
    QwXmlNode *element;
    QwOfficeXmlNsDecl *declarations;
    size_t declaration_count;
    QwXmlNode **children;
    size_t child_count;
    size_t child_capacity;
} QwOfficeXmlFrame;

typedef struct QwOfficeXmlParser {
    QwArena *arena;
    const uint8_t *data;
    size_t size;
    size_t position;
    size_t depth;
    size_t node_count;
    size_t text_bytes;
    QwOfficeXmlFrame stack[QW_XML_MAX_DEPTH];
    QwXmlNode *root;
    QwError *error;
} QwOfficeXmlParser;

/* --------------------------------------------------------------- basics --- */

static void qw_xml_fail(QwOfficeXmlParser *parser, QwStatus status,
                        const char *code, const char *message) {
    char location[QW_ERROR_LOCATION_SIZE];

    if (parser->error == NULL) {
        return;
    }
    qw_error_set(parser->error, status, code, message);
    snprintf(location, sizeof(location), "xml/offset/%lu",
             (unsigned long)parser->position);
    qw_error_set_location(parser->error, location);
}

static void *qw_xml_alloc(QwOfficeXmlParser *parser, size_t size) {
    void *memory = qw_arena_alloc(parser->arena, size, 1u);

    if (memory == NULL) {
        qw_xml_fail(parser, QW_STATUS_ERR_OUT_OF_MEMORY,
                    "office/xml_out_of_memory", "arena allocation failed");
    }
    return memory;
}

static void *qw_xml_zalloc(QwOfficeXmlParser *parser, size_t size) {
    void *memory = qw_arena_zalloc(parser->arena, size, 1u);

    if (memory == NULL) {
        qw_xml_fail(parser, QW_STATUS_ERR_OUT_OF_MEMORY,
                    "office/xml_out_of_memory", "arena allocation failed");
    }
    return memory;
}

static char *qw_xml_strndup(QwOfficeXmlParser *parser, const uint8_t *text,
                            size_t length) {
    char *copy = (char *)qw_xml_alloc(parser, length + 1u);

    if (copy == NULL) {
        return NULL;
    }
    if (length != 0) {
        memcpy(copy, text, length);
    }
    copy[length] = '\0';
    return copy;
}

static int qw_xml_is_space(uint8_t byte) {
    return byte == 0x20u || byte == 0x09u || byte == 0x0Au || byte == 0x0Du;
}

static int qw_xml_is_alpha(uint8_t byte) {
    return (byte >= (uint8_t)'a' && byte <= (uint8_t)'z') ||
           (byte >= (uint8_t)'A' && byte <= (uint8_t)'Z');
}

static int qw_xml_is_digit(uint8_t byte) {
    return byte >= (uint8_t)'0' && byte <= (uint8_t)'9';
}

static int qw_xml_is_hex_digit(uint8_t byte) {
    return qw_xml_is_digit(byte) ||
           (byte >= (uint8_t)'a' && byte <= (uint8_t)'f') ||
           (byte >= (uint8_t)'A' && byte <= (uint8_t)'F');
}

static uint32_t qw_xml_hex_value(uint8_t byte) {
    if (qw_xml_is_digit(byte)) {
        return (uint32_t)(byte - (uint8_t)'0');
    }
    if (byte >= (uint8_t)'a' && byte <= (uint8_t)'f') {
        return (uint32_t)(byte - (uint8_t)'a') + 10u;
    }
    return (uint32_t)(byte - (uint8_t)'A') + 10u;
}

/*
 * NameStartChar / NameChar as bytes. Any byte of a multi byte UTF-8 sequence
 * is accepted because the whole input was validated before parsing.
 */
static int qw_xml_is_name_start(uint8_t byte) {
    return qw_xml_is_alpha(byte) || byte == (uint8_t)'_' ||
           byte == (uint8_t)':' || byte >= 0x80u;
}

static int qw_xml_is_name_byte(uint8_t byte) {
    return qw_xml_is_name_start(byte) || qw_xml_is_digit(byte) ||
           byte == (uint8_t)'-' || byte == (uint8_t)'.';
}

static size_t qw_xml_name_length(const QwOfficeXmlParser *parser,
                                 size_t position) {
    size_t length;

    if (position >= parser->size ||
        !qw_xml_is_name_start(parser->data[position])) {
        return 0;
    }
    length = 1u;
    position++;
    while (position < parser->size &&
           qw_xml_is_name_byte(parser->data[position])) {
        position++;
        length++;
    }
    return length;
}

static void qw_xml_skip_space(QwOfficeXmlParser *parser) {
    while (parser->position < parser->size &&
           qw_xml_is_space(parser->data[parser->position])) {
        parser->position++;
    }
}

/* ----------------------------------------------------------------- utf8 --- */

static size_t qw_xml_utf8_write(uint8_t *out, uint32_t codepoint) {
    if (codepoint < 0x80u) {
        if (out != NULL) {
            out[0] = (uint8_t)codepoint;
        }
        return 1u;
    }
    if (codepoint < 0x800u) {
        if (out != NULL) {
            out[0] = (uint8_t)(0xC0u | (codepoint >> 6));
            out[1] = (uint8_t)(0x80u | (codepoint & 0x3Fu));
        }
        return 2u;
    }
    if (codepoint < 0x10000u) {
        if (out != NULL) {
            out[0] = (uint8_t)(0xE0u | (codepoint >> 12));
            out[1] = (uint8_t)(0x80u | ((codepoint >> 6) & 0x3Fu));
            out[2] = (uint8_t)(0x80u | (codepoint & 0x3Fu));
        }
        return 3u;
    }
    if (out != NULL) {
        out[0] = (uint8_t)(0xF0u | (codepoint >> 18));
        out[1] = (uint8_t)(0x80u | ((codepoint >> 12) & 0x3Fu));
        out[2] = (uint8_t)(0x80u | ((codepoint >> 6) & 0x3Fu));
        out[3] = (uint8_t)(0x80u | (codepoint & 0x3Fu));
    }
    return 4u;
}

/* XML 1.0 Char production for decoded character references. */
static int qw_xml_is_xml_char(uint32_t codepoint) {
    if (codepoint == 0x09u || codepoint == 0x0Au || codepoint == 0x0Du) {
        return 1;
    }
    if (codepoint >= 0x20u && codepoint <= 0xD7FFu) {
        return 1;
    }
    if (codepoint >= 0xE000u && codepoint <= 0xFFFDu) {
        return 1;
    }
    return codepoint >= 0x10000u && codepoint <= 0x10FFFFu;
}

static int qw_xml_is_continuation(uint8_t byte) {
    return (byte & 0xC0u) == 0x80u;
}

/*
 * Validates UTF-8. Returns 1 when the whole input is valid, -1 on an embedded
 * NUL (well-formed UTF-8 but not an XML character), and 0 on malformed UTF-8.
 */
static int qw_xml_validate_utf8(const uint8_t *data, size_t size) {
    size_t index = 0u;

    while (index < size) {
        uint8_t byte = data[index];

        if (byte < 0x80u) {
            if (byte == 0u) {
                return -1;
            }
            index++;
            continue;
        }
        if (byte < 0xC2u) {
            return 0;
        }
        if (byte < 0xE0u) {
            if (index + 1u >= size || !qw_xml_is_continuation(data[index + 1u])) {
                return 0;
            }
            index += 2u;
            continue;
        }
        if (byte < 0xF0u) {
            uint8_t second;
            if (index + 2u >= size) {
                return 0;
            }
            second = data[index + 1u];
            if (!qw_xml_is_continuation(second) ||
                !qw_xml_is_continuation(data[index + 2u])) {
                return 0;
            }
            if (byte == 0xE0u && second < 0xA0u) {
                return 0;
            }
            if (byte == 0xEDu && second > 0x9Fu) {
                return 0; /* UTF-16 surrogate half */
            }
            index += 3u;
            continue;
        }
        if (byte < 0xF5u) {
            uint8_t second;
            if (index + 3u >= size) {
                return 0;
            }
            second = data[index + 1u];
            if (!qw_xml_is_continuation(second) ||
                !qw_xml_is_continuation(data[index + 2u]) ||
                !qw_xml_is_continuation(data[index + 3u])) {
                return 0;
            }
            if (byte == 0xF0u && second < 0x90u) {
                return 0;
            }
            if (byte == 0xF4u && second > 0x8Fu) {
                return 0; /* above U+10FFFF */
            }
            index += 4u;
            continue;
        }
        return 0;
    }
    return 1;
}

/* -------------------------------------------------------------- entities --- */

static int qw_xml_named_entity(const uint8_t *name, size_t length,
                               uint32_t *codepoint) {
    if (length == 2u && memcmp(name, "lt", 2u) == 0) {
        *codepoint = (uint32_t)'<';
        return 1;
    }
    if (length == 2u && memcmp(name, "gt", 2u) == 0) {
        *codepoint = (uint32_t)'>';
        return 1;
    }
    if (length == 3u && memcmp(name, "amp", 3u) == 0) {
        *codepoint = (uint32_t)'&';
        return 1;
    }
    if (length == 4u && memcmp(name, "quot", 4u) == 0) {
        *codepoint = (uint32_t)'"';
        return 1;
    }
    if (length == 4u && memcmp(name, "apos", 4u) == 0) {
        *codepoint = (uint32_t)'\'';
        return 1;
    }
    return 0;
}

static int qw_xml_numeric_reference(const uint8_t *body, size_t length,
                                    uint32_t *codepoint) {
    size_t index = 0u;
    uint32_t base = 10u;
    uint64_t value = 0u;
    size_t digits = 0u;
    int overflow = 0;

    if (length == 0u) {
        return 0;
    }
    if (body[0] == (uint8_t)'x' || body[0] == (uint8_t)'X') {
        base = 16u;
        index = 1u;
    }
    for (; index < length; index++) {
        uint32_t digit;

        if (base == 16u) {
            if (!qw_xml_is_hex_digit(body[index])) {
                return 0;
            }
            digit = qw_xml_hex_value(body[index]);
        } else {
            if (!qw_xml_is_digit(body[index])) {
                return 0;
            }
            digit = (uint32_t)(body[index] - (uint8_t)'0');
        }
        if (!overflow) {
            value = value * base + digit;
            if (value > 0x10FFFFu) {
                overflow = 1;
            }
        }
        digits++;
    }
    if (digits == 0u || overflow || !qw_xml_is_xml_char((uint32_t)value)) {
        return 0;
    }
    *codepoint = (uint32_t)value;
    return 1;
}

/*
 * Classifies the entity reference starting at data[0] == '&'.
 *
 *   0 -> not a reference: emit the '&' literally and consume one byte
 *   1 -> decoded reference in *codepoint, *consumed bytes used
 *   2 -> unknown named reference: copy the *consumed bytes literally
 */
static int qw_xml_entity_reference(const uint8_t *data, size_t size,
                                   uint32_t *codepoint, size_t *consumed) {
    size_t index;

    *consumed = 1u;
    if (size < 2u || data[0] != (uint8_t)'&') {
        return 0;
    }
    if (data[1] == (uint8_t)'#') {
        size_t limit = size < (QW_XML_MAX_ENTITY_NAME + 3u)
                           ? size
                           : (QW_XML_MAX_ENTITY_NAME + 3u);
        size_t semicolon = 2u;

        while (semicolon < limit && data[semicolon] != (uint8_t)';') {
            semicolon++;
        }
        if (semicolon >= limit || data[semicolon] != (uint8_t)';') {
            return 0;
        }
        if (!qw_xml_numeric_reference(data + 2u, semicolon - 2u, codepoint)) {
            *codepoint = 0xFFFDu;
        }
        *consumed = semicolon + 1u;
        return 1;
    }
    if (!qw_xml_is_name_start(data[1])) {
        return 0;
    }
    index = 1u;
    while (index < size && index <= QW_XML_MAX_ENTITY_NAME &&
           qw_xml_is_name_byte(data[index])) {
        index++;
    }
    if (index >= size || data[index] != (uint8_t)';') {
        return 0;
    }
    if (qw_xml_named_entity(data + 1u, index - 1u, codepoint)) {
        *consumed = index + 1u;
        return 1;
    }
    *consumed = index + 1u;
    return 2;
}

/* Decodes all entity references; returns the decoded byte count. */
static size_t qw_xml_decode_entities(const uint8_t *data, size_t size,
                                     uint8_t *out) {
    size_t in = 0u;
    size_t produced = 0u;

    while (in < size) {
        if (data[in] != (uint8_t)'&') {
            if (out != NULL) {
                out[produced] = data[in];
            }
            in++;
            produced++;
            continue;
        }
        {
            uint32_t codepoint = 0u;
            size_t consumed = 1u;
            int kind = qw_xml_entity_reference(data + in, size - in,
                                               &codepoint, &consumed);

            if (kind == 0) {
                if (out != NULL) {
                    out[produced] = (uint8_t)'&';
                }
                produced++;
                in++;
            } else if (kind == 1) {
                produced += qw_xml_utf8_write(out != NULL ? out + produced
                                                          : NULL,
                                              codepoint);
                in += consumed;
            } else {
                if (out != NULL && consumed != 0u) {
                    memcpy(out + produced, data + in, consumed);
                }
                produced += consumed;
                in += consumed;
            }
        }
    }
    return produced;
}

/* ------------------------------------------------------------ namespaces --- */

static const char *qw_xml_ns_lookup(const QwOfficeXmlParser *parser,
                                    const char *prefix, size_t prefix_length,
                                    const QwOfficeXmlNsDecl *pending,
                                    size_t pending_count) {
    size_t index;

    for (index = pending_count; index > 0u; index--) {
        const QwOfficeXmlNsDecl *declaration = &pending[index - 1u];

        if (strlen(declaration->prefix) == prefix_length &&
            memcmp(declaration->prefix, prefix, prefix_length) == 0) {
            return declaration->uri;
        }
    }
    for (index = parser->depth; index > 0u; index--) {
        const QwOfficeXmlFrame *frame = &parser->stack[index - 1u];
        size_t inner;

        for (inner = frame->declaration_count; inner > 0u; inner--) {
            const QwOfficeXmlNsDecl *declaration = &frame->declarations[inner - 1u];

            if (strlen(declaration->prefix) == prefix_length &&
                memcmp(declaration->prefix, prefix, prefix_length) == 0) {
                return declaration->uri;
            }
        }
    }
    if (prefix_length == 3u && memcmp(prefix, "xml", 3u) == 0) {
        return QW_XML_NS_XML;
    }
    return NULL;
}

static const char *qw_xml_ns_normalize(const char *uri) {
    if (uri == NULL || uri[0] == '\0') {
        return NULL;
    }
    return uri;
}

static const char *qw_xml_local_name(const char *qname) {
    const char *colon = strrchr(qname, ':');

    return colon != NULL ? colon + 1 : qname;
}

static int qw_xml_is_xmlns(const char *qname) {
    return strcmp(qname, "xmlns") == 0 || strncmp(qname, "xmlns:", 6u) == 0;
}

/* ------------------------------------------------------------------- DOM --- */

static QwXmlNode *qw_xml_new_node(QwOfficeXmlParser *parser,
                                        QwXmlKind kind) {
    QwXmlNode *node;

    if (parser->node_count >= QW_XML_MAX_NODES) {
        qw_xml_fail(parser, QW_STATUS_ERR_RESOURCE_LIMIT, "office/xml_budget",
                    "more than 500000 XML nodes");
        return NULL;
    }
    node = (QwXmlNode *)qw_xml_zalloc(parser, sizeof(*node));
    if (node == NULL) {
        return NULL;
    }
    node->kind = kind;
    parser->node_count++;
    return node;
}

static int qw_xml_push_child(QwOfficeXmlParser *parser,
                             QwOfficeXmlFrame *frame,
                             QwXmlNode *node) {
    if (frame->child_count == frame->child_capacity) {
        size_t capacity = frame->child_capacity != 0u
                              ? frame->child_capacity * 2u
                              : 4u;
        QwXmlNode **grown = (QwXmlNode **)qw_xml_alloc(
            parser, capacity * sizeof(*grown));

        if (grown == NULL) {
            return 0;
        }
        if (frame->child_count != 0u) {
            memcpy(grown, frame->children,
                   frame->child_count * sizeof(*grown));
        }
        frame->children = grown;
        frame->child_capacity = capacity;
    }
    frame->children[frame->child_count] = node;
    frame->child_count++;
    frame->element->children = frame->children;
    frame->element->child_count = frame->child_count;
    return 1;
}

static int qw_xml_push_attribute(QwOfficeXmlParser *parser,
                                 QwXmlAttr **attributes,
                                 size_t *count, size_t *capacity,
                                 const QwXmlAttr *attribute) {
    if (*count == *capacity) {
        size_t grown_capacity = *capacity != 0u ? *capacity * 2u : 4u;
        QwXmlAttr *grown = (QwXmlAttr *)qw_xml_alloc(
            parser, grown_capacity * sizeof(*grown));

        if (grown == NULL) {
            return 0;
        }
        if (*count != 0u) {
            memcpy(grown, *attributes, *count * sizeof(*grown));
        }
        *attributes = grown;
        *capacity = grown_capacity;
    }
    (*attributes)[*count] = *attribute;
    (*count)++;
    return 1;
}

static int qw_xml_append_text(QwOfficeXmlParser *parser, const uint8_t *data,
                              size_t size, int decode_entities) {
    QwXmlNode *node;
    char *text;
    size_t decoded = decode_entities
                         ? qw_xml_decode_entities(data, size, NULL)
                         : size;

    if (decoded > QW_XML_MAX_TEXT_BYTES - parser->text_bytes) {
        qw_xml_fail(parser, QW_STATUS_ERR_RESOURCE_LIMIT, "office/xml_budget",
                    "more than 64 MiB of XML text");
        return 0;
    }
    node = qw_xml_new_node(parser, QW_XML_TEXT);
    if (node == NULL) {
        return 0;
    }
    text = (char *)qw_xml_alloc(parser, decoded + 1u);
    if (text == NULL) {
        return 0;
    }
    if (decode_entities) {
        qw_xml_decode_entities(data, size, (uint8_t *)text);
    } else if (size != 0u) {
        memcpy(text, data, size);
    }
    text[decoded] = '\0';
    node->text = text;
    node->text_size = decoded;
    parser->text_bytes += decoded;
    return qw_xml_push_child(parser, &parser->stack[parser->depth - 1u], node);
}

/* -------------------------------------------------------------- tokenizer --- */

static int qw_xml_parse_comment(QwOfficeXmlParser *parser) {
    size_t index = parser->position + 4u;

    while (index + 3u <= parser->size) {
        if (parser->data[index] == (uint8_t)'-' &&
            parser->data[index + 1u] == (uint8_t)'-' &&
            parser->data[index + 2u] == (uint8_t)'>') {
            parser->position = index + 3u;
            return 1;
        }
        index++;
    }
    qw_xml_fail(parser, QW_STATUS_ERR_FORMAT, "office/xml_truncated",
                "unterminated XML comment");
    return 0;
}

static int qw_xml_parse_processing_instruction(QwOfficeXmlParser *parser) {
    size_t index = parser->position + 2u;

    while (index + 2u <= parser->size) {
        if (parser->data[index] == (uint8_t)'?' &&
            parser->data[index + 1u] == (uint8_t)'>') {
            parser->position = index + 2u;
            return 1;
        }
        index++;
    }
    qw_xml_fail(parser, QW_STATUS_ERR_FORMAT, "office/xml_truncated",
                "unterminated XML processing instruction");
    return 0;
}

static int qw_xml_parse_cdata(QwOfficeXmlParser *parser) {
    size_t index = parser->position + 9u;
    size_t start = index;

    while (index + 3u <= parser->size) {
        if (parser->data[index] == (uint8_t)']' &&
            parser->data[index + 1u] == (uint8_t)']' &&
            parser->data[index + 2u] == (uint8_t)'>') {
            size_t length = index - start;

            parser->position = index + 3u;
            if (length == 0u) {
                return 1;
            }
            if (parser->depth == 0u) {
                qw_xml_fail(parser, QW_STATUS_ERR_FORMAT,
                            "office/xml_malformed",
                            "CDATA section outside the document element");
                return 0;
            }
            return qw_xml_append_text(parser, parser->data + start, length, 0);
        }
        index++;
    }
    qw_xml_fail(parser, QW_STATUS_ERR_FORMAT, "office/xml_truncated",
                "unterminated CDATA section");
    return 0;
}

static int qw_xml_parse_doctype(QwOfficeXmlParser *parser) {
    size_t position = parser->position + 9u;
    size_t subset_depth = 0u;
    uint8_t quote = 0u;

    if (position >= parser->size) {
        qw_xml_fail(parser, QW_STATUS_ERR_FORMAT, "office/xml_truncated",
                    "truncated DOCTYPE declaration");
        return 0;
    }
    if (!qw_xml_is_space(parser->data[position]) &&
        parser->data[position] != (uint8_t)'[' &&
        parser->data[position] != (uint8_t)'>') {
        qw_xml_fail(parser, QW_STATUS_ERR_FORMAT, "office/xml_malformed",
                    "malformed DOCTYPE declaration");
        return 0;
    }
    while (position < parser->size) {
        uint8_t byte = parser->data[position++];

        if (quote != 0u) {
            if (byte == quote) {
                quote = 0u;
            }
        } else if (byte == (uint8_t)'"' || byte == (uint8_t)'\'') {
            quote = byte;
        } else if (byte == (uint8_t)'[') {
            subset_depth++;
        } else if (byte == (uint8_t)']') {
            if (subset_depth > 0u) {
                subset_depth--;
            }
        } else if (byte == (uint8_t)'>' && subset_depth == 0u) {
            parser->position = position;
            return 1;
        }
    }
    qw_xml_fail(parser, QW_STATUS_ERR_FORMAT, "office/xml_truncated",
                "unterminated DOCTYPE declaration");
    return 0;
}

static int qw_xml_parse_start_tag(QwOfficeXmlParser *parser) {
    size_t name_start = parser->position + 1u;
    size_t name_length = qw_xml_name_length(parser, name_start);
    char *qname;
    QwXmlAttr *attributes = NULL;
    size_t attribute_count = 0u;
    size_t attribute_capacity = 0u;
    int self_closing = 0;

    if (name_length == 0u) {
        qw_xml_fail(parser, QW_STATUS_ERR_FORMAT, "office/xml_malformed",
                    "invalid element name");
        return 0;
    }
    if (parser->depth + 1u > QW_XML_MAX_DEPTH) {
        qw_xml_fail(parser, QW_STATUS_ERR_RESOURCE_LIMIT, "office/xml_budget",
                    "element nesting deeper than 128");
        return 0;
    }
    qname = qw_xml_strndup(parser, parser->data + name_start, name_length);
    if (qname == NULL) {
        return 0;
    }
    parser->position = name_start + name_length;

    for (;;) {
        uint8_t byte;
        size_t attribute_start;
        size_t attribute_length;
        size_t value_start;
        size_t value_end;
        size_t decoded;
        char *attribute_qname;
        char *value;
        QwXmlAttr attribute;
        size_t index;

        qw_xml_skip_space(parser);
        if (parser->position >= parser->size) {
            qw_xml_fail(parser, QW_STATUS_ERR_FORMAT, "office/xml_truncated",
                        "unexpected end of document inside a start tag");
            return 0;
        }
        byte = parser->data[parser->position];
        if (byte == (uint8_t)'>') {
            parser->position++;
            self_closing = 0;
            break;
        }
        if (byte == (uint8_t)'/') {
            if (parser->position + 1u >= parser->size) {
                qw_xml_fail(parser, QW_STATUS_ERR_FORMAT,
                            "office/xml_truncated",
                            "unexpected end of document inside a start tag");
                return 0;
            }
            if (parser->data[parser->position + 1u] != (uint8_t)'>') {
                qw_xml_fail(parser, QW_STATUS_ERR_FORMAT,
                            "office/xml_malformed",
                            "expected '>' after '/' in a start tag");
                return 0;
            }
            parser->position += 2u;
            self_closing = 1;
            break;
        }
        attribute_start = parser->position;
        attribute_length = qw_xml_name_length(parser, attribute_start);
        if (attribute_length == 0u) {
            qw_xml_fail(parser, QW_STATUS_ERR_FORMAT, "office/xml_malformed",
                        "invalid attribute name");
            return 0;
        }
        for (index = 0u; index < attribute_count; index++) {
            if (strlen(attributes[index].qname) == attribute_length &&
                memcmp(attributes[index].qname,
                       parser->data + attribute_start, attribute_length) == 0) {
                qw_xml_fail(parser, QW_STATUS_ERR_FORMAT,
                            "office/xml_malformed", "duplicate attribute");
                return 0;
            }
        }
        parser->position = attribute_start + attribute_length;
        qw_xml_skip_space(parser);
        if (parser->position >= parser->size) {
            qw_xml_fail(parser, QW_STATUS_ERR_FORMAT, "office/xml_truncated",
                        "unexpected end of document inside a start tag");
            return 0;
        }
        if (parser->data[parser->position] != (uint8_t)'=') {
            qw_xml_fail(parser, QW_STATUS_ERR_FORMAT, "office/xml_malformed",
                        "expected '=' after an attribute name");
            return 0;
        }
        parser->position++;
        qw_xml_skip_space(parser);
        if (parser->position >= parser->size) {
            qw_xml_fail(parser, QW_STATUS_ERR_FORMAT, "office/xml_truncated",
                        "unexpected end of document inside a start tag");
            return 0;
        }
        byte = parser->data[parser->position];
        if (byte != (uint8_t)'"' && byte != (uint8_t)'\'') {
            qw_xml_fail(parser, QW_STATUS_ERR_FORMAT, "office/xml_malformed",
                        "unquoted attribute value");
            return 0;
        }
        parser->position++;
        value_start = parser->position;
        value_end = value_start;
        while (value_end < parser->size &&
               parser->data[value_end] != byte) {
            if (parser->data[value_end] == (uint8_t)'<') {
                qw_xml_fail(parser, QW_STATUS_ERR_FORMAT,
                            "office/xml_malformed",
                            "'<' in an attribute value");
                return 0;
            }
            value_end++;
        }
        if (value_end >= parser->size) {
            qw_xml_fail(parser, QW_STATUS_ERR_FORMAT, "office/xml_truncated",
                        "unexpected end of document inside an attribute value");
            return 0;
        }
        decoded = qw_xml_decode_entities(parser->data + value_start,
                                         value_end - value_start, NULL);
        value = (char *)qw_xml_alloc(parser, decoded + 1u);
        if (value == NULL) {
            return 0;
        }
        qw_xml_decode_entities(parser->data + value_start,
                               value_end - value_start, (uint8_t *)value);
        value[decoded] = '\0';
        attribute_qname = qw_xml_strndup(parser,
                                         parser->data + attribute_start,
                                         attribute_length);
        if (attribute_qname == NULL) {
            return 0;
        }
        attribute.qname = attribute_qname;
        attribute.local = NULL;
        attribute.uri = NULL;
        attribute.value = value;
        if (!qw_xml_push_attribute(parser, &attributes, &attribute_count,
                                   &attribute_capacity, &attribute)) {
            return 0;
        }
        parser->position = value_end + 1u;
    }

    {
        QwOfficeXmlNsDecl *declarations = NULL;
        size_t declaration_count = 0u;
        QwXmlNode *node;
        const char *namespace_uri;
        const char *colon;
        size_t kept = 0u;
        size_t index;

        for (index = 0u; index < attribute_count; index++) {
            if (qw_xml_is_xmlns(attributes[index].qname)) {
                declaration_count++;
            }
        }
        if (declaration_count != 0u) {
            declarations = (QwOfficeXmlNsDecl *)qw_xml_alloc(
                parser, declaration_count * sizeof(*declarations));
            if (declarations == NULL) {
                return 0;
            }
            declaration_count = 0u;
            for (index = 0u; index < attribute_count; index++) {
                const char *attribute_qname = attributes[index].qname;

                if (strcmp(attribute_qname, "xmlns") == 0) {
                    declarations[declaration_count].prefix = "";
                } else if (strncmp(attribute_qname, "xmlns:", 6u) == 0) {
                    declarations[declaration_count].prefix = attribute_qname + 6u;
                } else {
                    continue;
                }
                declarations[declaration_count].uri = attributes[index].value;
                declaration_count++;
            }
        }

        node = qw_xml_new_node(parser, QW_XML_ELEMENT);
        if (node == NULL) {
            return 0;
        }
        node->qname = qname;
        node->local = qw_xml_local_name(qname);
        colon = strchr(qname, ':');
        if (colon == NULL || colon == qname) {
            namespace_uri = qw_xml_ns_lookup(parser, "", 0u, declarations,
                                             declaration_count);
        } else {
            size_t prefix_length = (size_t)(colon - qname);

            /*
             * A prefix with no declaration in scope has no namespace. Package
             * parts are produced by tools that always declare their prefixes;
             * treating an unknown one as "no namespace" keeps hand written
             * parts readable instead of rejecting the whole document.
             */
            namespace_uri = qw_xml_ns_lookup(parser, qname, prefix_length,
                                             declarations, declaration_count);
        }
        node->uri = qw_xml_ns_normalize(namespace_uri);

        for (index = 0u; index < attribute_count; index++) {
            QwXmlAttr *attribute = &attributes[index];
            const char *attribute_colon;

            if (qw_xml_is_xmlns(attribute->qname)) {
                continue;
            }
            attribute_colon = strchr(attribute->qname, ':');
            if (attribute_colon == NULL || attribute_colon == attribute->qname) {
                attribute->local = qw_xml_local_name(attribute->qname);
                attribute->uri = NULL;
            } else {
                size_t prefix_length =
                    (size_t)(attribute_colon - attribute->qname);

                namespace_uri = qw_xml_ns_lookup(
                    parser, attribute->qname, prefix_length, declarations,
                    declaration_count);
                attribute->local = qw_xml_local_name(attribute->qname);
                attribute->uri = qw_xml_ns_normalize(namespace_uri);
            }
            attributes[kept] = *attribute;
            kept++;
        }
        node->attributes = kept != 0u ? attributes : NULL;
        node->attribute_count = kept;

        if (parser->depth == 0u) {
            if (parser->root != NULL) {
                qw_xml_fail(parser, QW_STATUS_ERR_FORMAT,
                            "office/xml_malformed",
                            "more than one document element");
                return 0;
            }
            parser->root = node;
        } else if (!qw_xml_push_child(parser, &parser->stack[parser->depth - 1u],
                                      node)) {
            return 0;
        }
        if (!self_closing) {
            QwOfficeXmlFrame *frame = &parser->stack[parser->depth];

            memset(frame, 0, sizeof(*frame));
            frame->element = node;
            frame->declarations = declarations;
            frame->declaration_count = declaration_count;
            parser->depth++;
        }
    }
    return 1;
}

static int qw_xml_parse_end_tag(QwOfficeXmlParser *parser) {
    size_t name_start = parser->position + 2u;
    size_t name_length = qw_xml_name_length(parser, name_start);
    const QwXmlNode *element;

    if (name_length == 0u) {
        qw_xml_fail(parser, QW_STATUS_ERR_FORMAT, "office/xml_malformed",
                    "invalid end tag name");
        return 0;
    }
    if (parser->depth == 0u) {
        qw_xml_fail(parser, QW_STATUS_ERR_FORMAT, "office/xml_malformed",
                    "end tag without an open element");
        return 0;
    }
    element = parser->stack[parser->depth - 1u].element;
    if (strlen(element->qname) != name_length ||
        memcmp(element->qname, parser->data + name_start, name_length) != 0) {
        qw_xml_fail(parser, QW_STATUS_ERR_FORMAT, "office/xml_malformed",
                    "mismatched end tag");
        return 0;
    }
    parser->position = name_start + name_length;
    qw_xml_skip_space(parser);
    if (parser->position >= parser->size) {
        qw_xml_fail(parser, QW_STATUS_ERR_FORMAT, "office/xml_truncated",
                    "unexpected end of document inside an end tag");
        return 0;
    }
    if (parser->data[parser->position] != (uint8_t)'>') {
        qw_xml_fail(parser, QW_STATUS_ERR_FORMAT, "office/xml_malformed",
                    "expected '>' in an end tag");
        return 0;
    }
    parser->position++;
    parser->depth--;
    return 1;
}

static int qw_xml_parse_text(QwOfficeXmlParser *parser) {
    size_t start = parser->position;
    size_t end = start;

    while (end < parser->size && parser->data[end] != (uint8_t)'<') {
        end++;
    }
    parser->position = end;
    if (parser->depth == 0u) {
        size_t index;

        for (index = start; index < end; index++) {
            if (!qw_xml_is_space(parser->data[index])) {
                qw_xml_fail(parser, QW_STATUS_ERR_FORMAT,
                            "office/xml_malformed",
                            "text outside the document element");
                return 0;
            }
        }
        return 1;
    }
    return qw_xml_append_text(parser, parser->data + start, end - start, 1);
}

static int qw_xml_parse_markup(QwOfficeXmlParser *parser) {
    const uint8_t *data = parser->data;
    size_t position = parser->position;
    size_t remaining = parser->size - position;

    if (remaining < 2u) {
        qw_xml_fail(parser, QW_STATUS_ERR_FORMAT, "office/xml_truncated",
                    "unexpected end of document after '<'");
        return 0;
    }
    if (remaining >= 4u &&
        memcmp(data + position, "<!--", 4u) == 0) {
        return qw_xml_parse_comment(parser);
    }
    if (remaining >= 9u &&
        memcmp(data + position, "<![CDATA[", 9u) == 0) {
        return qw_xml_parse_cdata(parser);
    }
    if (remaining >= 9u &&
        memcmp(data + position, "<!DOCTYPE", 9u) == 0) {
        return qw_xml_parse_doctype(parser);
    }
    if (data[position + 1u] == (uint8_t)'?') {
        return qw_xml_parse_processing_instruction(parser);
    }
    if (data[position + 1u] == (uint8_t)'/') {
        return qw_xml_parse_end_tag(parser);
    }
    if (data[position + 1u] == (uint8_t)'!') {
        qw_xml_fail(parser, QW_STATUS_ERR_FORMAT, "office/xml_malformed",
                    "unsupported markup declaration");
        return 0;
    }
    if (qw_xml_is_name_start(data[position + 1u])) {
        return qw_xml_parse_start_tag(parser);
    }
    qw_xml_fail(parser, QW_STATUS_ERR_FORMAT, "office/xml_malformed",
                "expected a name after '<'");
    return 0;
}

static int qw_xml_parse_content(QwOfficeXmlParser *parser) {
    while (parser->position < parser->size) {
        if (parser->data[parser->position] == (uint8_t)'<') {
            if (!qw_xml_parse_markup(parser)) {
                return 0;
            }
        } else if (!qw_xml_parse_text(parser)) {
            return 0;
        }
    }
    if (parser->depth != 0u) {
        qw_xml_fail(parser, QW_STATUS_ERR_FORMAT, "office/xml_malformed",
                    "unclosed element at end of document");
        return 0;
    }
    return 1;
}

/* ------------------------------------------------------------ declaration --- */

static int qw_xml_ascii_equals_ci(const uint8_t *text, size_t length,
                                  const char *expected) {
    size_t index;
    size_t expected_length = strlen(expected);

    if (length != expected_length) {
        return 0;
    }
    for (index = 0u; index < length; index++) {
        uint8_t byte = text[index];

        if (byte >= (uint8_t)'A' && byte <= (uint8_t)'Z') {
            byte = (uint8_t)(byte + 32u);
        }
        if (byte != (uint8_t)expected[index]) {
            return 0;
        }
    }
    return 1;
}

static int qw_xml_encoding_supported(const uint8_t *value, size_t length,
                                     int source_utf16) {
    if (qw_xml_ascii_equals_ci(value, length, "utf-8")) {
        return 1;
    }
    if (source_utf16) {
        return qw_xml_ascii_equals_ci(value, length, "utf-16") ||
               qw_xml_ascii_equals_ci(value, length, "utf-16le") ||
               qw_xml_ascii_equals_ci(value, length, "utf-16be");
    }
    return 0;
}

static int qw_xml_parse_declaration(QwOfficeXmlParser *parser,
                                    int source_utf16) {
    const uint8_t *encoding = NULL;
    size_t encoding_length = 0u;

    parser->position += 5u; /* "<?xml" */
    for (;;) {
        size_t name_start;
        size_t name_length;
        uint8_t quote;
        size_t value_start;
        size_t value_length;

        qw_xml_skip_space(parser);
        if (parser->position >= parser->size) {
            qw_xml_fail(parser, QW_STATUS_ERR_FORMAT, "office/xml_truncated",
                        "unterminated XML declaration");
            return 0;
        }
        if (parser->data[parser->position] == (uint8_t)'?') {
            if (parser->position + 1u >= parser->size) {
                qw_xml_fail(parser, QW_STATUS_ERR_FORMAT,
                            "office/xml_truncated",
                            "unterminated XML declaration");
                return 0;
            }
            if (parser->data[parser->position + 1u] != (uint8_t)'>') {
                qw_xml_fail(parser, QW_STATUS_ERR_FORMAT,
                            "office/xml_malformed", "malformed XML declaration");
                return 0;
            }
            parser->position += 2u;
            break;
        }
        name_start = parser->position;
        while (parser->position < parser->size &&
               qw_xml_is_alpha(parser->data[parser->position])) {
            parser->position++;
        }
        name_length = parser->position - name_start;
        if (name_length == 0u) {
            qw_xml_fail(parser, QW_STATUS_ERR_FORMAT, "office/xml_malformed",
                        "malformed XML declaration");
            return 0;
        }
        qw_xml_skip_space(parser);
        if (parser->position >= parser->size) {
            qw_xml_fail(parser, QW_STATUS_ERR_FORMAT, "office/xml_truncated",
                        "unterminated XML declaration");
            return 0;
        }
        if (parser->data[parser->position] != (uint8_t)'=') {
            qw_xml_fail(parser, QW_STATUS_ERR_FORMAT, "office/xml_malformed",
                        "malformed XML declaration");
            return 0;
        }
        parser->position++;
        qw_xml_skip_space(parser);
        if (parser->position >= parser->size) {
            qw_xml_fail(parser, QW_STATUS_ERR_FORMAT, "office/xml_truncated",
                        "unterminated XML declaration");
            return 0;
        }
        quote = parser->data[parser->position];
        if (quote != (uint8_t)'"' && quote != (uint8_t)'\'') {
            qw_xml_fail(parser, QW_STATUS_ERR_FORMAT, "office/xml_malformed",
                        "malformed XML declaration");
            return 0;
        }
        parser->position++;
        value_start = parser->position;
        while (parser->position < parser->size &&
               parser->data[parser->position] != quote) {
            parser->position++;
        }
        if (parser->position >= parser->size) {
            qw_xml_fail(parser, QW_STATUS_ERR_FORMAT, "office/xml_truncated",
                        "unterminated XML declaration");
            return 0;
        }
        value_length = parser->position - value_start;
        if (name_length == 8u &&
            memcmp(parser->data + name_start, "encoding", 8u) == 0) {
            encoding = parser->data + value_start;
            encoding_length = value_length;
        }
        parser->position++;
    }
    if (encoding != NULL &&
        !qw_xml_encoding_supported(encoding, encoding_length, source_utf16)) {
        qw_xml_fail(parser, QW_STATUS_ERR_UNSUPPORTED, "office/xml_encoding",
                    "unsupported XML encoding (UTF-8 or BOM tagged UTF-16 "
                    "only)");
        return 0;
    }
    return 1;
}

/* --------------------------------------------------------------- decoding --- */

static int qw_xml_utf16_to_utf8(QwArena *arena, const uint8_t *data,
                                size_t size, int little_endian,
                                const uint8_t **out_data, size_t *out_size,
                                QwError *error) {
    size_t units;
    size_t index = 0u;
    size_t produced = 0u;
    uint8_t *converted;

    if ((size & 1u) != 0u) {
        qw_error_set(error, QW_STATUS_ERR_FORMAT, "office/xml_encoding",
                     "truncated UTF-16 code unit");
        return 0;
    }
    units = size / 2u;
    if (units > (((size_t)-1) - 4u) / 3u) {
        qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                     "office/xml_out_of_memory",
                     "UTF-16 input is too large to convert");
        return 0;
    }
    converted = (uint8_t *)qw_arena_alloc(arena, units * 3u + 1u, 1u);
    if (converted == NULL) {
        qw_error_set(error, QW_STATUS_ERR_OUT_OF_MEMORY,
                     "office/xml_out_of_memory", "arena allocation failed");
        return 0;
    }
    while (index < units) {
        uint32_t first = little_endian
                             ? (uint32_t)data[index * 2u] |
                                   ((uint32_t)data[index * 2u + 1u] << 8)
                             : ((uint32_t)data[index * 2u] << 8) |
                                   (uint32_t)data[index * 2u + 1u];
        uint32_t codepoint;

        index++;
        if (first == 0u) {
            qw_error_set(error, QW_STATUS_ERR_FORMAT, "office/xml_malformed",
                         "NUL character in XML markup");
            return 0;
        }
        if (first >= 0xD800u && first <= 0xDBFFu) {
            uint32_t second;

            if (index >= units) {
                qw_error_set(error, QW_STATUS_ERR_FORMAT,
                             "office/xml_encoding",
                             "unpaired UTF-16 surrogate");
                return 0;
            }
            second = little_endian
                         ? (uint32_t)data[index * 2u] |
                               ((uint32_t)data[index * 2u + 1u] << 8)
                         : ((uint32_t)data[index * 2u] << 8) |
                               (uint32_t)data[index * 2u + 1u];
            if (second < 0xDC00u || second > 0xDFFFu) {
                qw_error_set(error, QW_STATUS_ERR_FORMAT,
                             "office/xml_encoding",
                             "unpaired UTF-16 surrogate");
                return 0;
            }
            index++;
            codepoint = 0x10000u + ((first - 0xD800u) << 10) +
                        (second - 0xDC00u);
        } else if (first >= 0xDC00u && first <= 0xDFFFu) {
            qw_error_set(error, QW_STATUS_ERR_FORMAT, "office/xml_encoding",
                         "unpaired UTF-16 surrogate");
            return 0;
        } else {
            codepoint = first;
        }
        produced += qw_xml_utf8_write(converted + produced, codepoint);
    }
    *out_data = converted;
    *out_size = produced;
    return 1;
}

/* ------------------------------------------------------------ public API --- */

QwXmlDoc *qw_xml_parse(QwArena *arena, const uint8_t *data,
                                    size_t size, const QwLimits *limits,
                                    QwError *error) {
    QwOfficeXmlParser parser;
    QwXmlDoc *document;
    const uint8_t *text = data;
    size_t text_size = size;
    int source_utf16 = 0;

    /*
     * The Office XML contract fixes the parse budgets (128 nesting levels,
     * 500000 nodes, 64 MiB of text); QwLimits carries container budgets, so it
     * is intentionally not consulted here.
     */
    (void)limits;
    qw_error_clear(error);
    if (arena == NULL || (data == NULL && size != 0u)) {
        qw_error_set(error, QW_STATUS_ERR_INVALID_ARGUMENT,
                     "office/xml_argument", "arena and data are required");
        return NULL;
    }
    if (size >= 2u && data[0] == 0xFFu && data[1] == 0xFEu) {
        source_utf16 = 1;
        if (!qw_xml_utf16_to_utf8(arena, data + 2u, size - 2u, 1, &text,
                                  &text_size, error)) {
            return NULL;
        }
    } else if (size >= 2u && data[0] == 0xFEu && data[1] == 0xFFu) {
        source_utf16 = 1;
        if (!qw_xml_utf16_to_utf8(arena, data + 2u, size - 2u, 0, &text,
                                  &text_size, error)) {
            return NULL;
        }
    } else if (size >= 3u && data[0] == 0xEFu && data[1] == 0xBBu &&
               data[2] == 0xBFu) {
        text = data + 3u;
        text_size = size - 3u;
    }
    if (text_size == 0u) {
        qw_error_set(error, QW_STATUS_ERR_FORMAT, "office/xml_malformed",
                     "empty XML document");
        return NULL;
    }
    {
        int utf8_status = qw_xml_validate_utf8(text, text_size);

        if (utf8_status < 0) {
            qw_error_set(error, QW_STATUS_ERR_FORMAT, "office/xml_malformed",
                         "NUL character in XML markup");
            return NULL;
        }
        if (utf8_status == 0) {
            qw_error_set(error, QW_STATUS_ERR_FORMAT, "office/xml_encoding",
                         "invalid UTF-8 byte sequence");
            return NULL;
        }
    }

    memset(&parser, 0, sizeof(parser));
    parser.arena = arena;
    parser.data = text;
    parser.size = text_size;
    parser.error = error;

    if (text_size >= 5u &&
        memcmp(text, "<?xml", 5u) == 0 &&
        (text_size == 5u || qw_xml_is_space(text[5]) ||
         text[5] == (uint8_t)'?')) {
        if (!qw_xml_parse_declaration(&parser, source_utf16)) {
            return NULL;
        }
    }
    if (!qw_xml_parse_content(&parser)) {
        return NULL;
    }
    if (parser.root == NULL) {
        qw_xml_fail(&parser, QW_STATUS_ERR_FORMAT, "office/xml_malformed",
                    "missing document element");
        return NULL;
    }
    document = (QwXmlDoc *)qw_xml_zalloc(&parser, sizeof(*document));
    if (document == NULL) {
        return NULL;
    }
    document->arena = arena;
    document->root = parser.root;
    return document;
}

void qw_xml_close(QwXmlDoc *doc) {
    /* The arena owns every node; there is nothing to release here. */
    (void)doc;
}

const QwXmlNode *qw_xml_root(const QwXmlDoc *doc) {
    if (doc == NULL) {
        return NULL;
    }
    return doc->root;
}

const QwXmlNode *qw_xml_child(const QwXmlNode *parent,
                                           const char *uri, const char *local) {
    size_t index;

    if (parent == NULL || local == NULL) {
        return NULL;
    }
    for (index = 0u; index < parent->child_count; index++) {
        const QwXmlNode *child = parent->children[index];

        if (child->kind != QW_XML_ELEMENT ||
            strcmp(child->local, local) != 0) {
            continue;
        }
        if (uri == NULL) {
            if (child->uri == NULL) {
                return child;
            }
        } else if (child->uri != NULL && strcmp(child->uri, uri) == 0) {
            return child;
        }
    }
    return NULL;
}

const QwXmlNode *qw_xml_child_any(const QwXmlNode *parent,
                                               const char *local) {
    size_t index;

    if (parent == NULL || local == NULL) {
        return NULL;
    }
    for (index = 0u; index < parent->child_count; index++) {
        const QwXmlNode *child = parent->children[index];

        if (child->kind == QW_XML_ELEMENT &&
            strcmp(child->local, local) == 0) {
            return child;
        }
    }
    return NULL;
}

const char *qw_xml_attr(const QwXmlNode *node, const char *uri,
                               const char *local) {
    size_t index;

    if (node == NULL || local == NULL) {
        return NULL;
    }
    for (index = 0u; index < node->attribute_count; index++) {
        const QwXmlAttr *attribute = &node->attributes[index];

        if (strcmp(attribute->local, local) != 0) {
            continue;
        }
        if (uri == NULL) {
            if (attribute->uri == NULL) {
                return attribute->value;
            }
        } else if (attribute->uri != NULL &&
                   strcmp(attribute->uri, uri) == 0) {
            return attribute->value;
        }
    }
    return NULL;
}

const char *qw_xml_attr_any(const QwXmlNode *node,
                                   const char *local) {
    size_t index;

    if (node == NULL || local == NULL) {
        return NULL;
    }
    for (index = 0u; index < node->attribute_count; index++) {
        if (strcmp(node->attributes[index].local, local) == 0) {
            return node->attributes[index].value;
        }
    }
    return NULL;
}

static size_t qw_xml_text_measure(const QwXmlNode *node) {
    size_t total = 0u;
    size_t index;

    if (node->kind == QW_XML_TEXT) {
        return node->text_size;
    }
    for (index = 0u; index < node->child_count; index++) {
        total += qw_xml_text_measure(node->children[index]);
    }
    return total;
}

static void qw_xml_text_copy(const QwXmlNode *node, uint8_t **cursor) {
    size_t index;

    if (node->kind == QW_XML_TEXT) {
        if (node->text_size != 0u) {
            memcpy(*cursor, node->text, node->text_size);
            *cursor += node->text_size;
        }
        return;
    }
    for (index = 0u; index < node->child_count; index++) {
        qw_xml_text_copy(node->children[index], cursor);
    }
}

const char *qw_xml_text(const QwXmlDoc *doc,
                               const QwXmlNode *node) {
    size_t total;
    char *text;
    uint8_t *cursor;

    if (doc == NULL || node == NULL) {
        return "";
    }
    total = qw_xml_text_measure(node);
    text = (char *)qw_arena_alloc(doc->arena, total + 1u, 1u);
    if (text == NULL) {
        return "";
    }
    cursor = (uint8_t *)text;
    qw_xml_text_copy(node, &cursor);
    text[total] = '\0';
    return text;
}
