/**
 * @file
 *
 * @brief Trees the library builds (internal)
 *
 * @copyright Copyright (C) 2026 Antonio Nešić (nesic.antonio@gmail.com).
 * See COPYING for the status of this software.
 *
 * @author Antonio Nešić (nesic.antonio@gmail.com)
 */

#ifndef XP3_XP3TREE_H
#define XP3_XP3TREE_H

#include <stddef.h>

#include <libxml/tree.h>
#include <libxml/xmlstring.h>

#include "private/xp3atomic.h"

/*
 * The trees of fn:analyze-string, fn:json-to-xml, fn:parse-xml and
 * fn:parse-xml-fragment (doc/DESIGN.md 4.6). Each is an xmlDoc of its
 * own, held by an xp3Tree with a count that threads share, as the
 * count of a compiled expression is (xp3atomic.h). The document's
 * _private points to the holder, and its name to a marker that only
 * this file knows, which is how a node of such a tree is told from a
 * node of the application's documents: their _private belongs to the
 * application and is never read. Every node item of such a tree holds
 * a reference (xp3ItemFromNode(), xp3ItemRef()), and the evaluation
 * that built it holds one until it ends, so the tree is freed with the
 * last item or the end of the evaluation, whichever comes later.
 */
typedef struct _xp3Tree xp3Tree;

struct _xp3Tree {
    xp3SharedCount refs;
    xmlDocPtr doc;
    xmlNodePtr fragment;        /* a root that is not a child of doc, as
                                 * the element of fn:analyze-string, or
                                 * NULL; freed with the tree */
};

/* The namespace of the elements the library builds */
#define XP3_TREE_FN_NS "http://www.w3.org/2005/xpath-functions"

xp3Tree *
xp3TreeNew(xmlDocPtr doc);

xp3Tree *
xp3TreeOf(const xmlNode *node);

void
xp3TreeRef(xp3Tree *tree);

void
xp3TreeUnref(xp3Tree *tree);

/*
 * Building, with libxml2's tree API. Each returns NULL or -1 if memory
 * allocation failed, and leaves what it built in the tree, which is
 * freed as a whole.
 */
xmlNodePtr
xp3TreeAddElement(xmlDocPtr doc, xmlNodePtr parent, xmlNsPtr ns,
                  const char *name);

int
xp3TreeAddText(xmlDocPtr doc, xmlNodePtr parent, const xmlChar *text,
               size_t len);

int
xp3TreeSetAttribute(xmlNodePtr element, const char *name,
                    const xmlChar *value);

xmlNsPtr
xp3TreeDeclareFnNs(xmlNodePtr element);

#endif /* XP3_XP3TREE_H */
