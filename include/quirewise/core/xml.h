#ifndef QUIREWISE_CORE_XML_H
#define QUIREWISE_CORE_XML_H

/*
 * Minimal strict XML DOM with namespace resolution, UTF-8/UTF-16 input and
 * bounded depth/node/text budgets. A generic markup utility used by the Office
 * and ebook providers; no DTD validation, no external entities.
 */

#include "quirewise/core/base.h"
#include "quirewise/core/io.h"
#include "quirewise/types/status.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum QwXmlKind {
    QW_XML_ELEMENT = 0,
    QW_XML_TEXT = 1
} QwXmlKind;

typedef struct QwXmlAttr {
    const char *qname;
    const char *local;
    const char *uri;
    const char *value;
} QwXmlAttr;

typedef struct QwXmlNode QwXmlNode;
typedef struct QwXmlDoc QwXmlDoc;

struct QwXmlNode {
    QwXmlKind kind;
    const char *qname;
    const char *local;
    const char *uri;
    QwXmlAttr *attributes;
    size_t attribute_count;
    QwXmlNode **children;
    size_t child_count;
    const char *text; /* text node content, or NULL for elements */
    size_t text_size;
};

/* Parses an XML part (UTF-8/UTF-16 with BOM recognised). */
QwXmlDoc *qw_xml_parse(QwArena *arena, const uint8_t *data,
                                    size_t size, const QwLimits *limits,
                                    QwError *error);
void qw_xml_close(QwXmlDoc *doc);
const QwXmlNode *qw_xml_root(const QwXmlDoc *doc);

/* Child element by namespace URI and local name; NULL when absent. */
const QwXmlNode *qw_xml_child(const QwXmlNode *parent,
                                           const char *uri, const char *local);
/* Child element by local name only (convenience for namespaced parts). */
const QwXmlNode *qw_xml_child_any(const QwXmlNode *parent,
                                               const char *local);
const char *qw_xml_attr(const QwXmlNode *node, const char *uri,
                               const char *local);
const char *qw_xml_attr_any(const QwXmlNode *node,
                                   const char *local);
/* Concatenated descendant text (arena owned, never NULL). */
const char *qw_xml_text(const QwXmlDoc *doc,
                               const QwXmlNode *node);

#ifdef __cplusplus
}
#endif

#endif /* QUIREWISE_CORE_XML_H */
