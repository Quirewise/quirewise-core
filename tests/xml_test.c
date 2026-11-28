/*
 * Tests for the minimal XML DOM reader used by the Office package parts.
 *
 * The reader is internal (src/office_internal.h), so every case builds a DOM
 * from an in-memory document, checks the accessors, and destroys the arena.
 */

#include "quirewise/core/xml.h"

#include <stdio.h>
#include <string.h>

#define CHECK(condition)                                                     \
    do {                                                                     \
        if (!(condition)) {                                                  \
            fprintf(stderr, "FAIL: %s at line %d\n", #condition, __LINE__);  \
            return 1;                                                        \
        }                                                                    \
    } while (0)

typedef struct QwXmlTestDoc {
    QwArena *arena;
    QwXmlDoc *doc;
    QwError error;
} QwXmlTestDoc;

static void test_doc_init(QwXmlTestDoc *test) {
    test->arena = qw_arena_create(4096);
    test->doc = NULL;
    qw_error_clear(&test->error);
}

static int test_doc_parse(QwXmlTestDoc *test, const void *data, size_t size) {
    test->doc = qw_xml_parse(test->arena, (const uint8_t *)data, size,
                                    NULL, &test->error);
    return test->doc != NULL;
}

static void test_doc_free(QwXmlTestDoc *test) {
    qw_xml_close(test->doc);
    qw_arena_destroy(test->arena);
    test->arena = NULL;
    test->doc = NULL;
}

/* Parses a document that must be accepted. */
#define PARSE_LITERAL(test, literal)                                         \
    do {                                                                     \
        test_doc_init(&(test));                                              \
        CHECK(test_doc_parse(&(test), (literal), strlen(literal)));          \
    } while (0)

/* Parses a document that must be rejected with the given status and code. */
static int expect_error(const void *data, size_t size, QwStatus status,
                        const char *code) {
    QwXmlTestDoc test;
    int accepted;

    test_doc_init(&test);
    accepted = qw_xml_parse(test.arena, (const uint8_t *)data, size,
                                   NULL, &test.error) != NULL;
    if (accepted) {
        fprintf(stderr, "FAIL: document was accepted, expected %d/%s\n",
                (int)status, code != NULL ? code : "-");
        test_doc_free(&test);
        return 0;
    }
    if (test.error.status != status ||
        (code != NULL && strcmp(test.error.code, code) != 0)) {
        fprintf(stderr, "FAIL: expected %d/%s, got %d/%s\n", (int)status,
                code != NULL ? code : "-", (int)test.error.status,
                test.error.code);
        test_doc_free(&test);
        return 0;
    }
    test_doc_free(&test);
    return 1;
}

#define EXPECT_ERROR(data, size, status, code) \
    CHECK(expect_error((data), (size), (status), (code)))

#define EXPECT_LITERAL_ERROR(literal, status, code) \
    EXPECT_ERROR((literal), strlen(literal), status, code)

int main(void) {
    /* ---------------------------------------------------------- simple --- */
    {
        static const char xml[] = "<root><a x=\"1\">text</a></root>";
        QwXmlTestDoc test;
        const QwXmlNode *root;
        const QwXmlNode *a;

        PARSE_LITERAL(test, xml);
        root = qw_xml_root(test.doc);
        CHECK(root != NULL);
        CHECK(root->kind == QW_XML_ELEMENT);
        CHECK(strcmp(root->qname, "root") == 0);
        CHECK(strcmp(root->local, "root") == 0);
        CHECK(root->uri == NULL);
        CHECK(root->attribute_count == 0u);
        CHECK(root->child_count == 1u);
        CHECK(root->text == NULL);
        a = qw_xml_child(root, NULL, "a");
        CHECK(a != NULL);
        CHECK(strcmp(a->qname, "a") == 0);
        CHECK(a->attribute_count == 1u);
        CHECK(strcmp(qw_xml_attr(a, NULL, "x"), "1") == 0);
        CHECK(qw_xml_attr(a, NULL, "missing") == NULL);
        CHECK(strcmp(qw_xml_text(test.doc, a), "text") == 0);
        CHECK(strcmp(qw_xml_text(test.doc, root), "text") == 0);
        /* The root accessor also accepts the document pointer only. */
        CHECK(qw_xml_root(NULL) == NULL);
        test_doc_free(&test);
    }

    /* ------------------------------------------------------ namespaces --- */
    {
        static const char xml[] =
            "<root xmlns=\"urn:def\" xmlns:p=\"urn:p\" xmlns:q=\"urn:q\">"
            "<p:item p:kind=\"pre\" plain=\"v\"><child/></p:item>"
            "<nested xmlns=\"urn:inner\"><deep/></nested>"
            "<plain xmlns=\"\"><bare/></plain>"
            "<p:shadow xmlns:p=\"urn:p2\"><p:inner/></p:shadow>"
            "</root>";
        QwXmlTestDoc test;
        const QwXmlNode *root;
        const QwXmlNode *item;
        const QwXmlNode *nested;
        const QwXmlNode *plain;
        const QwXmlNode *shadow;

        PARSE_LITERAL(test, xml);
        root = qw_xml_root(test.doc);
        CHECK(root != NULL);
        CHECK(strcmp(root->local, "root") == 0);
        CHECK(strcmp(root->uri, "urn:def") == 0);
        /* xmlns/xmlns:p/xmlns:q are declarations, not attributes. */
        CHECK(root->attribute_count == 0u);
        CHECK(root->child_count == 4u);

        item = qw_xml_child(root, "urn:p", "item");
        CHECK(item != NULL);
        CHECK(strcmp(item->qname, "p:item") == 0);
        CHECK(strcmp(item->local, "item") == 0);
        CHECK(item->uri != NULL && strcmp(item->uri, "urn:p") == 0);
        CHECK(strcmp(qw_xml_attr(item, "urn:p", "kind"), "pre") == 0);
        CHECK(qw_xml_attr(item, NULL, "kind") == NULL);
        CHECK(strcmp(qw_xml_attr(item, NULL, "plain"), "v") == 0);
        CHECK(qw_xml_attr(item, "urn:p", "plain") == NULL);
        CHECK(strcmp(qw_xml_attr_any(item, "kind"), "pre") == 0);
        CHECK(item->attribute_count == 2u);
        /* The default namespace still applies inside the prefixed element. */
        CHECK(qw_xml_child(item, "urn:def", "child") != NULL);
        CHECK(qw_xml_child(item, NULL, "child") == NULL);

        nested = qw_xml_child(root, "urn:inner", "nested");
        CHECK(nested != NULL);
        CHECK(strcmp(nested->uri, "urn:inner") == 0);
        CHECK(qw_xml_child(nested, "urn:inner", "deep") != NULL);
        CHECK(qw_xml_child(nested, NULL, "deep") == NULL);
        /* Nested declarations shadow the outer default namespace. */
        CHECK(qw_xml_child(root, "urn:def", "nested") == NULL);

        plain = qw_xml_child(root, NULL, "plain");
        CHECK(plain != NULL);
        CHECK(plain->uri == NULL);
        CHECK(qw_xml_child(plain, NULL, "bare") != NULL);
        CHECK(qw_xml_child(plain, "urn:def", "bare") == NULL);

        /* A nested redeclaration shadows the outer binding, including for the
         * element that carries the declaration. */
        shadow = qw_xml_child(root, "urn:p2", "shadow");
        CHECK(shadow != NULL);
        CHECK(qw_xml_child(root, "urn:p", "shadow") == NULL);
        CHECK(strcmp(shadow->uri, "urn:p2") == 0);
        CHECK(qw_xml_child(shadow, "urn:p2", "inner") != NULL);
        CHECK(qw_xml_child(shadow, "urn:p", "inner") == NULL);

        CHECK(qw_xml_child_any(root, "item") != NULL);
        CHECK(qw_xml_child_any(root, "missing") == NULL);
        test_doc_free(&test);
    }

    /* The implicit xml prefix is bound without a declaration. */
    {
        static const char xml[] = "<r xml:space=\"preserve\"/>";
        QwXmlTestDoc test;
        const QwXmlNode *root;

        PARSE_LITERAL(test, xml);
        root = qw_xml_root(test.doc);
        CHECK(root != NULL);
        CHECK(strcmp(qw_xml_attr(
                         root, "http://www.w3.org/XML/1998/namespace",
                         "space"),
                     "preserve") == 0);
        CHECK(qw_xml_attr(root, NULL, "space") == NULL);
        CHECK(strcmp(qw_xml_attr_any(root, "space"), "preserve") == 0);
        test_doc_free(&test);
    }

    /* An undeclared prefix has no namespace in scope: uri stays NULL. */
    {
        static const char xml[] = "<r><p:x a=\"1\"/></r>";
        QwXmlTestDoc test;
        const QwXmlNode *root;
        const QwXmlNode *x;

        PARSE_LITERAL(test, xml);
        root = qw_xml_root(test.doc);
        x = qw_xml_child_any(root, "x");
        CHECK(x != NULL);
        CHECK(strcmp(x->qname, "p:x") == 0);
        CHECK(strcmp(x->local, "x") == 0);
        CHECK(x->uri == NULL);
        CHECK(strcmp(qw_xml_attr(x, NULL, "a"), "1") == 0);
        test_doc_free(&test);
    }

    /* --------------------------------------------------------- entities --- */
    {
        static const char xml[] =
            "<r t=\"a&amp;b &#x4E2D;&#20013; &quot;q&quot;\">"
            "&lt;x&gt; &amp; &#x4E2D;&#20013; &apos;a&apos;</r>";
        QwXmlTestDoc test;
        const QwXmlNode *root;

        PARSE_LITERAL(test, xml);
        root = qw_xml_root(test.doc);
        CHECK(root != NULL);
        CHECK(strcmp(qw_xml_attr(root, NULL, "t"),
                     "a&b " "\xE4\xB8\xAD\xE4\xB8\xAD" " \"q\"") == 0);
        CHECK(strcmp(qw_xml_text(test.doc, root),
                     "<x> & " "\xE4\xB8\xAD\xE4\xB8\xAD" " 'a'") == 0);
        test_doc_free(&test);
    }

    /* Unknown entities stay literal, invalid numeric references become U+FFFD. */
    {
        static const char xml[] =
            "<r a=\"&nbsp;x\">a&nbsp;b&foo;c&amp;</r>";
        QwXmlTestDoc test;
        const QwXmlNode *root;

        PARSE_LITERAL(test, xml);
        root = qw_xml_root(test.doc);
        CHECK(root != NULL);
        CHECK(strcmp(qw_xml_attr(root, NULL, "a"), "&nbsp;x") == 0);
        CHECK(strcmp(qw_xml_text(test.doc, root),
                     "a&nbsp;b&foo;c&") == 0);
        test_doc_free(&test);
    }
    {
        static const char xml[] =
            "<r>&#xZZ; &#0; &#xD800; &#x110000; &#;</r>";
        static const char expected[] =
            "\xEF\xBF\xBD \xEF\xBF\xBD \xEF\xBF\xBD \xEF\xBF\xBD "
            "\xEF\xBF\xBD";
        QwXmlTestDoc test;
        const char *text;

        PARSE_LITERAL(test, xml);
        text = qw_xml_text(test.doc, qw_xml_root(test.doc));
        CHECK(text != NULL);
        CHECK(strlen(text) == strlen(expected));
        CHECK(memcmp(text, expected, strlen(expected)) == 0);
        test_doc_free(&test);
    }

    /* ------------------------------------------------------------ CDATA --- */
    {
        static const char xml[] = "<r><![CDATA[<a>&amp;]]>tail</r>";
        static const char expected[] = "<a>&amp;tail";
        QwXmlTestDoc test;

        PARSE_LITERAL(test, xml);
        CHECK(strcmp(qw_xml_text(test.doc, qw_xml_root(test.doc)),
                     expected) == 0);
        test_doc_free(&test);
    }
    {
        static const char xml[] = "<r>a<![CDATA[<b>]]>c</r>";
        QwXmlTestDoc test;

        PARSE_LITERAL(test, xml);
        CHECK(strcmp(qw_xml_text(test.doc, qw_xml_root(test.doc)),
                     "a<b>c") == 0);
        test_doc_free(&test);
    }

    /* ------------------------------- comments, PIs, doctype, declaration --- */
    {
        static const char xml[] =
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<!DOCTYPE root [\n"
            "  <!ENTITY custom \"ignored\">\n"
            "  <!ELEMENT root (#PCDATA)>\n"
            "]>\n"
            "<!-- leading comment --><root><?target data?>"
            "<a>one<!-- middle -->two</a>&custom;</root>\n";
        QwXmlTestDoc test;
        const QwXmlNode *root;
        const QwXmlNode *a;

        PARSE_LITERAL(test, xml);
        root = qw_xml_root(test.doc);
        CHECK(root != NULL);
        CHECK(strcmp(root->local, "root") == 0);
        CHECK(root->child_count == 2u); /* <a> and the literal entity text */
        a = qw_xml_child(root, NULL, "a");
        CHECK(a != NULL);
        CHECK(strcmp(qw_xml_text(test.doc, a), "onetwo") == 0);
        CHECK(strcmp(qw_xml_text(test.doc, root),
                     "onetwo&custom;") == 0);
        test_doc_free(&test);
    }
    /* Single quoted declaration and a declaration without encoding. */
    {
        static const char xml[] =
            "<?xml version='1.0'?><root/>";
        QwXmlTestDoc test;

        PARSE_LITERAL(test, xml);
        CHECK(strcmp(qw_xml_root(test.doc)->local, "root") == 0);
        test_doc_free(&test);
    }

    /* --------------------------------------------- self closing and text --- */
    {
        static const char xml[] = "<r><empty/><void attr=\"\"/></r>";
        QwXmlTestDoc test;
        const QwXmlNode *root;
        const QwXmlNode *empty;
        const QwXmlNode *void_node;

        PARSE_LITERAL(test, xml);
        root = qw_xml_root(test.doc);
        empty = qw_xml_child(root, NULL, "empty");
        void_node = qw_xml_child(root, NULL, "void");
        CHECK(empty != NULL && empty->child_count == 0u);
        CHECK(void_node != NULL);
        CHECK(strcmp(qw_xml_attr(void_node, NULL, "attr"), "") == 0);
        CHECK(qw_xml_text(test.doc, empty) != NULL);
        CHECK(strcmp(qw_xml_text(test.doc, empty), "") == 0);
        CHECK(strcmp(qw_xml_text(test.doc, root), "") == 0);
        test_doc_free(&test);
    }
    {
        static const char xml[] = "<r/>";
        QwXmlTestDoc test;
        const QwXmlNode *root;

        PARSE_LITERAL(test, xml);
        root = qw_xml_root(test.doc);
        CHECK(root != NULL);
        CHECK(strcmp(root->qname, "r") == 0);
        CHECK(root->child_count == 0u);
        test_doc_free(&test);
    }

    /* ------------------------------- multiple text runs around children --- */
    {
        static const char xml[] = "<r>a<b>B</b>c<d/>e</r>";
        QwXmlTestDoc test;
        const QwXmlNode *root;
        const QwXmlNode *b;
        const QwXmlNode *d;

        PARSE_LITERAL(test, xml);
        root = qw_xml_root(test.doc);
        CHECK(root->child_count == 5u);
        CHECK(strcmp(qw_xml_text(test.doc, root), "aBce") == 0);
        b = qw_xml_child(root, NULL, "b");
        d = qw_xml_child(root, NULL, "d");
        CHECK(b != NULL && strcmp(qw_xml_text(test.doc, b), "B") == 0);
        CHECK(d != NULL && strcmp(qw_xml_text(test.doc, d), "") == 0);
        test_doc_free(&test);
    }
    /* Whitespace is preserved byte for byte. */
    {
        static const char xml[] = "<r>  x\n y  </r>";
        static const char expected[] = "  x\n y  ";
        QwXmlTestDoc test;
        const char *text;

        PARSE_LITERAL(test, xml);
        text = qw_xml_text(test.doc, qw_xml_root(test.doc));
        CHECK(strlen(text) == strlen(expected));
        CHECK(memcmp(text, expected, strlen(expected)) == 0);
        test_doc_free(&test);
    }
    /* Text may contain a bare '>' but not a '<'. */
    {
        static const char xml[] = "<r>1 > 0</r>";
        QwXmlTestDoc test;

        PARSE_LITERAL(test, xml);
        CHECK(strcmp(qw_xml_text(test.doc, qw_xml_root(test.doc)),
                     "1 > 0") == 0);
        test_doc_free(&test);
    }
    /* Text ordering across nested elements. */
    {
        static const char xml[] = "<r>x<a>y</a>z</r>";
        QwXmlTestDoc test;

        PARSE_LITERAL(test, xml);
        CHECK(strcmp(qw_xml_text(test.doc, qw_xml_root(test.doc)),
                     "xyz") == 0);
        test_doc_free(&test);
    }

    /* ---------------------------------------------------------- UTF-16BE --- */
    {
        static const uint8_t xml[] = {
            0xFEu, 0xFFu,                            /* BOM, big endian */
            0x00u, 0x3Cu, 0x00u, 0x72u, 0x00u, 0x3Eu, /* <r> */
            0x4Eu, 0x2Du,                            /* U+4E2D */
            0xD8u, 0x3Du, 0xDEu, 0x00u,              /* U+1F600 */
            0x00u, 0x3Cu, 0x00u, 0x2Fu, 0x00u, 0x72u, 0x00u, 0x3Eu /* </r> */
        };
        static const char expected[] =
            "\xE4\xB8\xAD" "\xF0\x9F\x98\x80";
        QwXmlTestDoc test;
        const char *text;

        test_doc_init(&test);
        CHECK(test_doc_parse(&test, xml, sizeof(xml)));
        CHECK(strcmp(qw_xml_root(test.doc)->local, "r") == 0);
        text = qw_xml_text(test.doc, qw_xml_root(test.doc));
        CHECK(strlen(text) == strlen(expected));
        CHECK(memcmp(text, expected, strlen(expected)) == 0);
        test_doc_free(&test);
    }
    /* UTF-16LE with BOM. */
    {
        static const uint8_t xml[] = {
            0xFFu, 0xFEu,                            /* BOM, little endian */
            0x3Cu, 0x00u, 0x72u, 0x00u, 0x3Eu, 0x00u, /* <r> */
            0x78u, 0x00u,                            /* x */
            0x3Cu, 0x00u, 0x2Fu, 0x00u, 0x72u, 0x00u, 0x3Eu, 0x00u /* </r> */
        };
        QwXmlTestDoc test;

        test_doc_init(&test);
        CHECK(test_doc_parse(&test, xml, sizeof(xml)));
        CHECK(strcmp(qw_xml_text(test.doc, qw_xml_root(test.doc)),
                     "x") == 0);
        test_doc_free(&test);
    }
    /* UTF-8 BOM is skipped. */
    {
        static const uint8_t xml[] = {
            0xEFu, 0xBBu, 0xBFu, '<', 'r', '>', 'b', 'o', 'm', '<', '/', 'r',
            '>'
        };
        QwXmlTestDoc test;

        test_doc_init(&test);
        CHECK(test_doc_parse(&test, xml, sizeof(xml)));
        CHECK(strcmp(qw_xml_text(test.doc, qw_xml_root(test.doc)),
                     "bom") == 0);
        test_doc_free(&test);
    }

    /* ----------------------------------------------- malformed documents --- */
    EXPECT_LITERAL_ERROR("<r><a></r></a>", QW_STATUS_ERR_FORMAT,
                         "office/xml_malformed");
    EXPECT_LITERAL_ERROR("<r><a></b></r>", QW_STATUS_ERR_FORMAT,
                         "office/xml_malformed");
    EXPECT_LITERAL_ERROR("<r a=1/>", QW_STATUS_ERR_FORMAT,
                         "office/xml_malformed");
    EXPECT_LITERAL_ERROR("<r a=\"1\" a=\"2\"/>", QW_STATUS_ERR_FORMAT,
                         "office/xml_malformed");
    EXPECT_LITERAL_ERROR("<r>a < b</r>", QW_STATUS_ERR_FORMAT,
                         "office/xml_malformed");
    EXPECT_LITERAL_ERROR("<r><", QW_STATUS_ERR_FORMAT, "office/xml_truncated");
    EXPECT_LITERAL_ERROR("<r><a", QW_STATUS_ERR_FORMAT,
                         "office/xml_truncated");
    EXPECT_LITERAL_ERROR("<r><a x=\"1\"", QW_STATUS_ERR_FORMAT,
                         "office/xml_truncated");
    EXPECT_LITERAL_ERROR("<r><!-- open", QW_STATUS_ERR_FORMAT,
                         "office/xml_truncated");
    EXPECT_LITERAL_ERROR("<r>", QW_STATUS_ERR_FORMAT,
                         "office/xml_malformed");
    EXPECT_LITERAL_ERROR("<a/><b/>", QW_STATUS_ERR_FORMAT,
                         "office/xml_malformed");
    EXPECT_LITERAL_ERROR("junk<r/>", QW_STATUS_ERR_FORMAT,
                         "office/xml_malformed");
    EXPECT_LITERAL_ERROR("", QW_STATUS_ERR_FORMAT, "office/xml_malformed");
    EXPECT_LITERAL_ERROR(
        "<?xml version=\"1.0\" encoding=\"ISO-8859-1\"?><r/>",
        QW_STATUS_ERR_UNSUPPORTED, "office/xml_encoding");
    {
        static const uint8_t bad_utf8[] = {'<', 'r', '>', 0xC3u, 0x28u,
                                           '<', '/', 'r', '>'};
        static const uint8_t overlong[] = {'<', 'r', '>', 0xC0u, 0x80u,
                                           '<', '/', 'r', '>'};
        static const uint8_t nul_byte[] = {'<', 'r', '>', 0x00u, '<', '/', 'r',
                                           '>'};

        EXPECT_ERROR(bad_utf8, sizeof(bad_utf8), QW_STATUS_ERR_FORMAT,
                     "office/xml_encoding");
        EXPECT_ERROR(overlong, sizeof(overlong), QW_STATUS_ERR_FORMAT,
                     "office/xml_encoding");
        EXPECT_ERROR(nul_byte, sizeof(nul_byte), QW_STATUS_ERR_FORMAT,
                     "office/xml_malformed");
    }

    /* Nesting budgets: 128 levels are accepted, 129 are a resource error. */
    {
        char deep[129u * 3u + 1u];
        size_t index;
        size_t length = 0u;

        for (index = 0u; index < 129u; index++) {
            deep[length++] = '<';
            deep[length++] = 'd';
            deep[length++] = '>';
        }
        deep[length] = '\0';
        EXPECT_ERROR(deep, length, QW_STATUS_ERR_RESOURCE_LIMIT,
                     "office/xml_budget");
    }
    {
        char deep[128u * 7u + 1u];
        QwXmlTestDoc test;
        const QwXmlNode *node;
        size_t index;
        size_t length = 0u;

        for (index = 0u; index < 128u; index++) {
            deep[length++] = '<';
            deep[length++] = 'd';
            deep[length++] = '>';
        }
        for (index = 0u; index < 128u; index++) {
            deep[length++] = '<';
            deep[length++] = '/';
            deep[length++] = 'd';
            deep[length++] = '>';
        }
        deep[length] = '\0';
        test_doc_init(&test);
        CHECK(test_doc_parse(&test, deep, length));
        node = qw_xml_root(test.doc);
        for (index = 0u; index < 127u; index++) {
            CHECK(node != NULL);
            node = qw_xml_child(node, NULL, "d");
        }
        CHECK(node != NULL);
        CHECK(node->child_count == 0u);
        CHECK(strcmp(qw_xml_text(test.doc,
                                        qw_xml_root(test.doc)),
                     "") == 0);
        test_doc_free(&test);
    }

    /* ------------------------------------------------- accessor edges ------ */
    {
        static const char xml[] =
            "<r xmlns=\"urn:d\" xmlns:p=\"urn:p\">"
            "<p:x a=\"1\" p:b=\"2\"/>"
            "<y c=\"3\"/>"
            "</r>";
        QwXmlTestDoc test;
        const QwXmlNode *root;
        const QwXmlNode *x;
        const QwXmlNode *y;

        PARSE_LITERAL(test, xml);
        root = qw_xml_root(test.doc);
        CHECK(root->child_count == 2u);
        x = qw_xml_child(root, "urn:p", "x");
        y = qw_xml_child(root, "urn:d", "y");
        CHECK(x != NULL);
        CHECK(y != NULL);
        CHECK(qw_xml_child(root, NULL, "x") == NULL);
        CHECK(qw_xml_child(root, "urn:d", "x") == NULL);
        CHECK(qw_xml_child(root, "urn:d", "y") != NULL);
        CHECK(qw_xml_child(root, NULL, "y") == NULL);
        CHECK(qw_xml_child(root, "urn:d", "missing") == NULL);
        CHECK(qw_xml_child(NULL, NULL, "x") == NULL);
        CHECK(qw_xml_child_any(root, "x") != NULL);
        CHECK(qw_xml_child_any(root, "y") != NULL);
        CHECK(qw_xml_child_any(root, "missing") == NULL);
        CHECK(qw_xml_child_any(NULL, "x") == NULL);

        CHECK(strcmp(qw_xml_attr(x, NULL, "a"), "1") == 0);
        CHECK(qw_xml_attr(x, "urn:p", "a") == NULL);
        CHECK(strcmp(qw_xml_attr(x, "urn:p", "b"), "2") == 0);
        CHECK(qw_xml_attr(x, NULL, "b") == NULL);
        CHECK(strcmp(qw_xml_attr_any(x, "a"), "1") == 0);
        CHECK(strcmp(qw_xml_attr_any(x, "b"), "2") == 0);
        CHECK(qw_xml_attr_any(x, "missing") == NULL);
        CHECK(strcmp(qw_xml_attr(y, NULL, "c"), "3") == 0);
        CHECK(strcmp(qw_xml_attr_any(y, "c"), "3") == 0);
        CHECK(qw_xml_attr(y, "urn:d", "c") == NULL);
        CHECK(qw_xml_attr(NULL, NULL, "a") == NULL);
        CHECK(qw_xml_attr_any(NULL, "a") == NULL);
        CHECK(qw_xml_text(NULL, NULL) != NULL);
        CHECK(strcmp(qw_xml_text(NULL, NULL), "") == 0);
        CHECK(strcmp(qw_xml_text(test.doc, NULL), "") == 0);
        test_doc_free(&test);
    }
    /* uri == NULL matches no-namespace nodes only. */
    {
        static const char xml[] = "<r><a/><b xmlns=\"urn:u\"/></r>";
        QwXmlTestDoc test;
        const QwXmlNode *root;

        PARSE_LITERAL(test, xml);
        root = qw_xml_root(test.doc);
        CHECK(qw_xml_child(root, NULL, "a") != NULL);
        CHECK(qw_xml_child(root, NULL, "b") == NULL);
        CHECK(qw_xml_child(root, "urn:u", "b") != NULL);
        CHECK(qw_xml_child(root, "", "b") == NULL);
        test_doc_free(&test);
    }

    printf("core xml: DOM, namespaces, entities, encodings and budgets ok\n");
    return 0;
}
