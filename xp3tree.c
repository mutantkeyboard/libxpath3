/*
 * xp3tree.c: trees the library builds
 *
 * The holder of the documents that fn:analyze-string, fn:json-to-xml,
 * fn:parse-xml and fn:parse-xml-fragment build (doc/DESIGN.md 4.6),
 * and the few calls of libxml2's tree API that the builders share.
 *
 * A document is marked as the library's by its name, which points to
 * a marker of this file, as libxslt marks its result tree fragments.
 * Its _private points to the holder. libxml2 frees the name of a
 * document, so the marker is taken away before the document is freed.
 * The documents have no dictionary, apart from those of fn:parse-xml,
 * which keep the parser's.
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <limits.h>
#include <string.h>

#include <libxml/tree.h>
#include <libxml/xmlmemory.h>
#include <libxml/xmlstring.h>

#include "private/xp3atomic.h"
#include "private/xp3tree.h"

/* The name of every document the library builds. Only its address
 * counts. */
static const char xp3TreeMarker[] = " libxpath3 tree";

/**
 * Create the holder of a tree, with one reference. The document gets
 * the marker and points to the holder; its URL is left as it is. A
 * document passed in must have no name, as those of xmlNewDoc() and
 * of the XML parser have none.
 *
 * @param doc  the document to hold, taken over also on failure, or
 *             NULL for a new empty one
 * @returns the holder, or NULL if memory allocation failed
 */
xp3Tree *
xp3TreeNew(xmlDocPtr doc) {
    xp3Tree *tree;

    if (doc == NULL) {
        doc = xmlNewDoc(BAD_CAST "1.0");
        if (doc == NULL)
            return(NULL);
    }
    tree = xmlMalloc(sizeof(*tree));
    if (tree == NULL) {
        xmlFreeDoc(doc);
        return(NULL);
    }
    memset(tree, 0, sizeof(*tree));
    if (xp3SharedCountInit(&tree->refs) < 0) {
        xmlFree(tree);
        xmlFreeDoc(doc);
        return(NULL);
    }
    tree->doc = doc;
    /* Documents of xmlNewDoc() and of the XML parser have no name */
    doc->name = (char *) xp3TreeMarker;
    doc->_private = tree;
    return(tree);
}

/**
 * Get the holder of the tree a node is in, if the library built it.
 *
 * @param node  the node, an xmlAttr cast to xmlNode included
 * @returns the holder, borrowed, or NULL for a node of any other
 *          document
 */
xp3Tree *
xp3TreeOf(const xmlNode *node) {
    const xmlDoc *doc = node->doc;

    if ((doc == NULL) || (doc->name != xp3TreeMarker))
        return(NULL);
    return((xp3Tree *) doc->_private);
}

/**
 * Add a reference to a tree.
 *
 * @param tree  the tree
 */
void
xp3TreeRef(xp3Tree *tree) {
    xp3SharedCountIncrement(&tree->refs);
}

/**
 * Release a reference to a tree, and free the tree with the last one.
 *
 * @param tree  the tree, or NULL
 */
void
xp3TreeUnref(xp3Tree *tree) {
    xmlDocPtr doc;

    if ((tree == NULL) || !xp3SharedCountDecrement(&tree->refs))
        return;
    doc = tree->doc;
    if (tree->fragment != NULL)
        xmlFreeNode(tree->fragment);
    doc->name = NULL;
    doc->_private = NULL;
    xmlFreeDoc(doc);
    xp3SharedCountFree(&tree->refs);
    xmlFree(tree);
}

/*
 * Building
 *
 * In older libxml2 versions, 2.9 among them, the functions that make
 * nodes don't check every allocation: xmlNewNode() can leave an
 * element without a name, xmlNewNs() a namespace without a URI,
 * xmlNewTextLen() a text node without content and xmlNewProp() an
 * attribute without a name or value. So each node is checked here and
 * freed if it is incomplete.
 */

/**
 * Create an element and append it to the children of a parent.
 *
 * @param doc     the document of the tree
 * @param parent  the parent, the document node included, or NULL for
 *                none
 * @param ns      the namespace, declared on the element or above, or
 *                NULL for none
 * @param name    the local name
 * @returns the element, or NULL if memory allocation failed
 */
xmlNodePtr
xp3TreeAddElement(xmlDocPtr doc, xmlNodePtr parent, xmlNsPtr ns,
                  const char *name) {
    xmlNodePtr element = xmlNewDocNode(doc, ns, BAD_CAST name, NULL);

    if (element == NULL)
        return(NULL);
    if (element->name == NULL) {
        xmlFreeNode(element);
        return(NULL);
    }
    if (parent == NULL)
        return(element);
    if (xmlAddChild(parent, element) == NULL) {
        xmlFreeNode(element);
        return(NULL);
    }
    return(element);
}

/**
 * Append text to the children of a parent, unless it is empty: XDM
 * has no empty text nodes (XDM 3.1, 6.7.1). The last child of the
 * parent must not be text, which libxml2 would merge it into.
 *
 * @param doc     the document of the tree
 * @param parent  the parent
 * @param text    the text in UTF-8, not necessarily terminated
 * @param len     its length in bytes
 * @returns 0, or -1 if memory allocation failed or len is above
 *          INT_MAX
 */
int
xp3TreeAddText(xmlDocPtr doc, xmlNodePtr parent, const xmlChar *text,
               size_t len) {
    xmlNodePtr node;

    if (len == 0)
        return(0);
    if (len > INT_MAX)
        return(-1);
    node = xmlNewDocTextLen(doc, text, (int) len);
    if (node == NULL)
        return(-1);
    if (node->content == NULL) {
        xmlFreeNode(node);
        return(-1);
    }
    if (xmlAddChild(parent, node) == NULL) {
        xmlFreeNode(node);
        return(-1);
    }
    return(0);
}

/**
 * Add an attribute in no namespace, with its value taken as it is.
 *
 * @param element  the element
 * @param name     the local name
 * @param value    the value in UTF-8
 * @returns 0, or -1 if memory allocation failed
 */
int
xp3TreeSetAttribute(xmlNodePtr element, const char *name,
                    const xmlChar *value) {
    xmlAttrPtr attr = xmlNewProp(element, BAD_CAST name, value);

    if (attr == NULL)
        return(-1);
    if ((attr->name == NULL) ||
        ((value[0] != 0) &&
         ((attr->children == NULL) || (attr->children->content == NULL)))) {
        xmlRemoveProp(attr);
        return(-1);
    }
    return(0);
}

/**
 * Declare the fn namespace as the default namespace of an element, and
 * put the element in it.
 *
 * @param element  the element
 * @returns the namespace, or NULL if memory allocation failed
 */
xmlNsPtr
xp3TreeDeclareFnNs(xmlNodePtr element) {
    xmlNsPtr ns = xmlNewNs(element, BAD_CAST XP3_TREE_FN_NS, NULL);

    if (ns == NULL)
        return(NULL);
    /* Left in element->nsDef and freed with the tree */
    if (ns->href == NULL)
        return(NULL);
    xmlSetNs(element, ns);
    return(ns);
}
