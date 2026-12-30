/*
 * xp3fnnode.c: the functions on nodes
 *
 * Implementations of the node functions of F&O 3.1,
 * https://www.w3.org/TR/2017/REC-xpath-functions-31-20170321/, bound
 * to their signatures in xp3func.c. The evaluator has applied the
 * function conversion rules to the arguments already, so a node()?
 * argument is the empty sequence or one node.
 *
 * Nodes are read through the XDM view of xp3nodes.c, which has no
 * namespace nodes (doc/DESIGN.md 4.5). The forms without a node
 * argument take the context item, which must be a node.
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <libxml/tree.h>
#include <libxml/valid.h>
#include <libxml/xmlmemory.h>
#include <libxml/xmlstring.h>
#include <libxml/xmlversion.h>

#include "private/xp3context.h"
#include "private/xp3func.h"
#include "private/xp3nodes.h"
#include "private/xp3ops.h"
#include "private/xp3types.h"
#include "private/xp3value.h"

/*
 * Helpers
 */

/*
 * The node of a call: its node()? argument, or the context item for
 * the form without one. Returns 1, 0 for the empty sequence, or -1
 * after recording an error.
 */
static int
argNode(xp3FuncCall *call, xp3Value **args, int count, xmlNodePtr *node) {
    xp3Item item;

    *node = NULL;
    if (count == 0) {
        if (xp3FuncFocus(call, &item, NULL, NULL) < 0)
            return(-1);
        if (item.kind != XP3_ITEM_NODE) {
            xp3FuncError(call, XP3_ERR_XPTY0004, "the context item is not "
                         "a node");
            return(-1);
        }
    } else if (xp3ValueCount(args[0]) == 0) {
        return(0);
    } else if (xp3ValueItemAt(args[0], 0, &item) <= 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    } else {
        /* The argument keeps the node's tree */
        xp3ItemUnref(item);
    }
    *node = item.u.node;
    return(1);
}

/* A new string-like value as the result: checked against the byte
 * limit and counted as made */
static xp3Value *
newString(xp3FuncCall *call, xp3TypeId type, const xmlChar *str) {
    size_t len = (str != NULL) ? strlen((const char *) str) : 0;

    if ((xp3FuncStringFits(call, len) < 0) || (xp3FuncBytes(call, len) < 0))
        return(NULL);
    return(xp3FuncAtomic(call, xp3AtomicNewString(type, str, len)));
}

/*
 * Names
 */

/**
 * fn:node-name#0 and #1 (F&O 3.1, 2.1): the name of an element or
 * attribute with its prefix, or the target of a processing
 * instruction in no namespace. Other nodes and the empty sequence
 * give the empty sequence.
 *
 * @param call   the call
 * @param args   the node, node()?
 * @param count  0 or 1
 * @returns an xs:QName or the empty sequence, or NULL on error
 */
xp3Value *
xp3FnNodeName(xp3FuncCall *call, xp3Value **args, int count) {
    xmlNodePtr node;
    int ret = argNode(call, args, count, &node);

    if (ret < 0)
        return(NULL);
    if ((ret == 0) || (xp3NodeLocalName(node) == NULL))
        return(xp3ValueEmpty());
    return(xp3FuncAtomic(call, xp3AtomicNewQName(xp3NodeNamespaceUri(node),
                                                 xp3NodePrefix(node),
                                                 xp3NodeLocalName(node))));
}

/**
 * fn:name#0 and #1 (F&O 3.1, 13.1): the name of a node as it is
 * written, "prefix:local" or just the local name without a prefix.
 * Nodes without a name and the empty sequence give "".
 *
 * @param call   the call
 * @param args   the node, node()?
 * @param count  0 or 1
 * @returns an xs:string, or NULL on error
 */
xp3Value *
xp3FnName(xp3FuncCall *call, xp3Value **args, int count) {
    const xmlChar *prefix;
    const xmlChar *local;
    xmlNodePtr node;
    xp3Value *result;
    xmlChar *name;
    size_t prefixLen;
    size_t localLen;
    int ret = argNode(call, args, count, &node);

    if (ret < 0)
        return(NULL);
    if (ret == 0)
        return(newString(call, XP3_TYPE_STRING, NULL));
    local = xp3NodeLocalName(node);
    prefix = xp3NodePrefix(node);
    if ((local == NULL) || (prefix == NULL) || (prefix[0] == 0))
        return(newString(call, XP3_TYPE_STRING, local));

    prefixLen = strlen((const char *) prefix);
    localLen = strlen((const char *) local);
    name = xmlMalloc(prefixLen + localLen + 2);
    if (name == NULL) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(NULL);
    }
    memcpy(name, prefix, prefixLen);
    name[prefixLen] = ':';
    memcpy(name + prefixLen + 1, local, localLen + 1);
    result = newString(call, XP3_TYPE_STRING, name);
    xmlFree(name);
    return(result);
}

/**
 * fn:local-name#0 and #1 (F&O 3.1, 13.2): the local part of the name
 * of a node, the target of a processing instruction. Nodes without a
 * name and the empty sequence give "".
 *
 * @param call   the call
 * @param args   the node, node()?
 * @param count  0 or 1
 * @returns an xs:string, or NULL on error
 */
xp3Value *
xp3FnLocalName(xp3FuncCall *call, xp3Value **args, int count) {
    xmlNodePtr node;
    int ret = argNode(call, args, count, &node);

    if (ret < 0)
        return(NULL);
    return(newString(call, XP3_TYPE_STRING,
                     (ret > 0) ? xp3NodeLocalName(node) : NULL));
}

/**
 * fn:namespace-uri#0 and #1 (F&O 3.1, 13.3): the namespace URI of the
 * name of an element or attribute. Names in no namespace, other nodes
 * and the empty sequence give "".
 *
 * @param call   the call
 * @param args   the node, node()?
 * @param count  0 or 1
 * @returns an xs:anyURI, or NULL on error
 */
xp3Value *
xp3FnNamespaceUri(xp3FuncCall *call, xp3Value **args, int count) {
    xmlNodePtr node;
    int ret = argNode(call, args, count, &node);

    if (ret < 0)
        return(NULL);
    return(newString(call, XP3_TYPE_ANY_URI,
                     (ret > 0) ? xp3NodeNamespaceUri(node) : NULL));
}

/*
 * Tree shape
 */

/**
 * fn:root#0 and #1 (F&O 3.1, 13.5): the root of the tree a node is
 * in, a document node or, in a tree without one, the node without a
 * parent. The empty sequence gives the empty sequence.
 *
 * @param call   the call
 * @param args   the node, node()?
 * @param count  0 or 1
 * @returns a node or the empty sequence, or NULL on error
 */
xp3Value *
xp3FnRoot(xp3FuncCall *call, xp3Value **args, int count) {
    xmlNodePtr node;
    xp3Value *result;
    int ret = argNode(call, args, count, &node);

    if (ret < 0)
        return(NULL);
    if (ret == 0)
        return(xp3ValueEmpty());
    result = xp3ValueSingle(xp3ItemFromNode(xp3NodeRoot(node)));
    if (result == NULL)
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
    return(result);
}

/**
 * fn:has-children#0 and #1 (F&O 3.1, 13.7): whether a node has a
 * child in XDM. Attributes are not children, and neither are the
 * libxml2 nodes XDM has no node for. The empty sequence gives false.
 *
 * @param call   the call
 * @param args   the node, node()?
 * @param count  0 or 1
 * @returns an xs:boolean, or NULL on error
 */
xp3Value *
xp3FnHasChildren(xp3FuncCall *call, xp3Value **args, int count) {
    xmlNodePtr node;
    int ret = argNode(call, args, count, &node);

    if (ret < 0)
        return(NULL);
    return(xp3FuncAtomic(call, xp3AtomicNewBoolean(
        (ret > 0) && (xp3AxisNext(XP3_AXIS_CHILD, node, NULL) != NULL))));
}

/*
 * Whether ancestor is a proper ancestor of node, through the parents
 * of XDM, in which an attribute's parent is its element. Counts a step
 * per parent visited. Returns 1, 0, or -1 after recording LIMIT.
 */
static int
isAncestor(xp3FuncCall *call, xmlNodePtr ancestor, xmlNodePtr node) {
    for (node = xp3NodeParent(node); node != NULL;
         node = xp3NodeParent(node)) {
        if (xp3FuncSteps(call, 1) < 0)
            return(-1);
        if (node == ancestor)
            return(1);
    }
    return(0);
}

/*
 * fn:innermost or fn:outermost: the nodes in document order without
 * duplicates, then one pass. In document order, the nodes below a
 * node, its attributes included, follow it with no other node between
 * them. So if a node of the sequence has another one below it, the
 * next one is below it, and the outermost node of the sequence above
 * a node is the last one kept before it: that one is kept, and every
 * node between them is below it and so not kept.
 */
static xp3Value *
extremeNodes(xp3FuncCall *call, xp3Value *nodes, int innermost) {
    xp3SeqBuilder builder;
    xp3Iter iter;
    xp3Item item;
    size_t kept = 0;
    size_t i;
    int ret;

    if (xp3ValueCount(nodes) <= 1)
        return(xp3ValueRef(nodes));
    xp3FuncBuilderInit(call, &builder);
    xp3IterInit(&iter, nodes);
    while ((ret = xp3IterNext(&iter, &item)) > 0) {
        if (xp3FuncBuilderAdd(call, &builder, item) < 0)
            goto error;
    }
    if (ret < 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        goto error;
    }
    if (xp3FuncSortNodes(call, &builder) < 0)
        goto error;

    for (i = 0; i < builder.count; i++) {
        xmlNodePtr node = builder.items[i].u.node;

        if (innermost && (i + 1 < builder.count))
            ret = isAncestor(call, node, builder.items[i + 1].u.node);
        else if (!innermost && (kept > 0))
            ret = isAncestor(call, builder.items[kept - 1].u.node, node);
        else
            ret = 0;
        if (ret < 0) {
            /* Keep the nodes kept and those not looked at, so that
             * each is released once */
            while (i < builder.count)
                builder.items[kept++] = builder.items[i++];
            builder.count = kept;
            goto error;
        }
        if (ret == 0)
            builder.items[kept++] = builder.items[i];
        else
            xp3ItemUnref(builder.items[i]);
    }
    builder.count = kept;
    return(xp3FuncBuilderFinish(call, &builder));

error:
    xp3SeqBuilderClear(&builder);
    return(NULL);
}

/**
 * fn:innermost (F&O 3.1, 13.8): the nodes that are not an ancestor of
 * another node of the sequence, in document order without duplicates.
 *
 * @param call   the call
 * @param args   the nodes, node()*
 * @param count  1
 * @returns the nodes, or NULL on error
 */
xp3Value *
xp3FnInnermost(xp3FuncCall *call, xp3Value **args, int count) {
    (void) count;
    return(extremeNodes(call, args[0], 1));
}

/**
 * fn:outermost (F&O 3.1, 13.9): the nodes that have no ancestor in the
 * sequence, in document order without duplicates.
 *
 * @param call   the call
 * @param args   the nodes, node()*
 * @param count  1
 * @returns the nodes, or NULL on error
 */
xp3Value *
xp3FnOutermost(xp3FuncCall *call, xp3Value **args, int count) {
    (void) count;
    return(extremeNodes(call, args[0], 0));
}

/*
 * Paths
 */

/* The start of a path in a tree whose root is not a document node */
#define XP3_PATH_ROOT "Q{" XP3_NS_FN "}root()"

/* A step of a path: a node below the root, and its position among its
 * like siblings, which an attribute doesn't have */
typedef struct {
    xmlNodePtr node;
    size_t position;
} xp3PathStep;

/*
 * Whether a sibling counts for the position of a node: a node of the
 * same kind, with the same expanded name for an element and the same
 * target for a processing instruction. Text nodes and comments have no
 * name, so each of the same kind counts.
 */
static int
isLikeSibling(xmlNodePtr node, xmlNodePtr sibling) {
    const xmlChar *localName = xp3NodeLocalName(node);
    const xmlChar *siblingLocalName = xp3NodeLocalName(sibling);
    const xmlChar *uri = xp3NodeNamespaceUri(node);
    const xmlChar *siblingUri = xp3NodeNamespaceUri(sibling);

    if (xp3NodeGetKind(sibling) != xp3NodeGetKind(node))
        return(0);
    if (!xmlStrEqual(siblingLocalName, localName))
        return(0);
    return(xmlStrEqual(siblingUri, uri));
}

/*
 * The position of a node among its like siblings, from 1. The siblings
 * are those of XDM, so a run of adjacent text nodes counts once.
 * Counts a step per preceding sibling. Returns 0, or -1 after recording
 * LIMIT.
 */
static int
stepPosition(xp3FuncCall *call, xmlNodePtr node, size_t *position) {
    xmlNodePtr sibling;

    *position = 1;
    for (sibling = xp3AxisNext(XP3_AXIS_PRECEDING_SIBLING, node, NULL);
         sibling != NULL;
         sibling = xp3AxisNext(XP3_AXIS_PRECEDING_SIBLING, node, sibling)) {
        if (xp3FuncSteps(call, 1) < 0)
            return(-1);
        if (isLikeSibling(node, sibling))
            (*position)++;
    }
    return(0);
}

/*
 * The steps of the path to a node, one for each ancestor-or-self below
 * the root, from the top down, and whether the root is a document
 * node. Counts a step per ancestor and per preceding sibling. Returns
 * 0, or -1 after recording an error. *steps is NULL when the node is
 * the root; otherwise the caller frees it.
 */
static int
pathSteps(xp3FuncCall *call, xmlNodePtr node, xp3PathStep **steps,
          size_t *count, int *underDocument) {
    xmlNodePtr root = node;
    xmlNodePtr parent;
    xmlNodePtr cur;
    xp3PathStep *list;
    size_t depth = 0;
    size_t i;

    *steps = NULL;
    *count = 0;

    /* The depth first, so that the steps are allocated once */
    for (parent = xp3NodeParent(node); parent != NULL;
         parent = xp3NodeParent(parent)) {
        if (xp3FuncSteps(call, 1) < 0)
            return(-1);
        depth++;
        root = parent;
    }
    *underDocument = (xp3NodeGetKind(root) == XP3_NODE_DOCUMENT);
    if (depth == 0)
        return(0);

    if (depth > SIZE_MAX / sizeof(xp3PathStep)) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    list = xmlMalloc(depth * sizeof(xp3PathStep));
    if (list == NULL) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }

    /* Then the steps from the node up, filled in from the end */
    cur = node;
    for (i = depth; i > 0; i--) {
        xp3PathStep *step = &list[i - 1];

        step->node = cur;
        step->position = 0;
        if (xp3NodeGetKind(cur) != XP3_NODE_ATTRIBUTE) {
            if (stepPosition(call, cur, &step->position) < 0) {
                xmlFree(list);
                return(-1);
            }
        }
        cur = xp3NodeParent(cur);
    }
    *steps = list;
    *count = depth;
    return(0);
}

/*
 * A path is written in two passes over its steps, first counting the
 * bytes and then copying them (xp3NodeAddText()), so it is allocated
 * once. out is NULL in the first pass.
 */

/* "[position]" */
static size_t
addPosition(xmlChar *out, size_t length, size_t position) {
    char text[32];

    snprintf(text, sizeof(text), "[%zu]", position);
    return(xp3NodeAddText(out, length, BAD_CAST text));
}

/* "Q{uri}local", with an empty uri for a name in no namespace */
static size_t
addExpandedName(xmlChar *out, size_t length, const xmlNode *node) {
    length = xp3NodeAddText(out, length, BAD_CAST "Q{");
    length = xp3NodeAddText(out, length, xp3NodeNamespaceUri(node));
    length = xp3NodeAddText(out, length, BAD_CAST "}");
    return(xp3NodeAddText(out, length, xp3NodeLocalName(node)));
}

/* A step, "/" and the form F&O 3.1, 13.6 gives the kind of node */
static size_t
addStep(xmlChar *out, size_t length, const xp3PathStep *step) {
    const xmlNode *node = step->node;
    int hasPosition = 1;

    length = xp3NodeAddText(out, length, BAD_CAST "/");
    switch (xp3NodeGetKind(node)) {
        case XP3_NODE_ELEMENT:
            length = addExpandedName(out, length, node);
            break;
        case XP3_NODE_ATTRIBUTE:
            /* No position, and a name in no namespace as it is */
            hasPosition = 0;
            length = xp3NodeAddText(out, length, BAD_CAST "@");
            if (xp3NodeNamespaceUri(node) == NULL)
                length = xp3NodeAddText(out, length, xp3NodeLocalName(node));
            else
                length = addExpandedName(out, length, node);
            break;
        case XP3_NODE_TEXT:
            length = xp3NodeAddText(out, length, BAD_CAST "text()");
            break;
        case XP3_NODE_COMMENT:
            length = xp3NodeAddText(out, length, BAD_CAST "comment()");
            break;
        case XP3_NODE_PI:
            length = xp3NodeAddText(out, length,
                                    BAD_CAST "processing-instruction(");
            length = xp3NodeAddText(out, length, xp3NodeLocalName(node));
            length = xp3NodeAddText(out, length, BAD_CAST ")");
            break;
        default:
            /* A document node is always a root */
            break;
    }
    if (!hasPosition)
        return(length);
    return(addPosition(out, length, step->position));
}

/* The whole path, with the start of a tree without a document node */
static size_t
addPath(xmlChar *out, const xp3PathStep *steps, size_t count,
        int underDocument) {
    size_t length = 0;
    size_t i;

    if (!underDocument)
        length = xp3NodeAddText(out, length, BAD_CAST XP3_PATH_ROOT);
    for (i = 0; i < count; i++)
        length = addStep(out, length, &steps[i]);
    return(length);
}

/* The path of the steps as the result, checked against the limits
 * before it is built and counted as made */
static xp3Value *
pathString(xp3FuncCall *call, const xp3PathStep *steps, size_t count,
           int underDocument) {
    size_t length = addPath(NULL, steps, count, underDocument);
    xp3Atomic *atomic;
    xmlChar *path;

    if (length > XP3_STRING_MAX) {
        xp3FuncError(call, XP3_ERR_LIMIT, "the result of fn:path would "
                     "be longer than 2 GB");
        return(NULL);
    }
    if (xp3FuncStringFits(call, length) < 0)
        return(NULL);
    if (xp3FuncBytes(call, length) < 0)
        return(NULL);

    path = xmlMalloc(length + 1);
    if (path == NULL) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(NULL);
    }
    addPath(path, steps, count, underDocument);
    path[length] = 0;
    atomic = xp3AtomicNewString(XP3_TYPE_STRING, path, length);
    xmlFree(path);
    return(xp3FuncAtomic(call, atomic));
}

/**
 * fn:path#0 and #1 (F&O 3.1, 13.6): a path that selects a node from
 * the root of its tree, "/" for a document node. Each ancestor-or-self
 * below the root is a step, an element with its expanded name and its
 * position among the siblings of that name, an attribute with its
 * name, and other nodes with their kind test and position. In a tree
 * whose root is not a document node, the path starts with
 * Q{http://www.w3.org/2005/xpath-functions}root(), which is all of the
 * path of such a root. The empty sequence gives the empty sequence.
 *
 * @param call   the call
 * @param args   the node, node()?
 * @param count  0 or 1
 * @returns an xs:string or the empty sequence, or NULL on error
 */
xp3Value *
xp3FnPath(xp3FuncCall *call, xp3Value **args, int count) {
    xp3PathStep *steps;
    size_t stepCount;
    int underDocument;
    xmlNodePtr node;
    xp3Value *result;
    int ret = argNode(call, args, count, &node);

    if (ret < 0)
        return(NULL);
    if (ret == 0)
        return(xp3ValueEmpty());
    if (xp3NodeGetKind(node) == XP3_NODE_DOCUMENT)
        return(newString(call, XP3_TYPE_STRING, BAD_CAST "/"));

    if (pathSteps(call, node, &steps, &stepCount, &underDocument) < 0)
        return(NULL);
    result = pathString(call, steps, stepCount, underDocument);
    xmlFree(steps);
    return(result);
}

/*
 * Namespaces and language
 *
 * The in-scope namespaces of an element and its xml:lang are read from
 * the public fields of the tree, never with libxml2's lookups:
 * xmlSearchNs() can add the xml namespace to doc->oldNs, which would
 * change a tree that is only read, and xmlGetNsList() and
 * xmlNodeGetLang() allocate, so a failed allocation would look like no
 * namespace or no language (doc/DESIGN.md 4.5).
 */

static int
isElement(const xmlNode *node) {
    return(xp3NodeGetKind(node) == XP3_NODE_ELEMENT);
}

/* Whether a declaration binds its prefix: one with an empty URI, as
 * xmlns="" or XML 1.1's xmlns:p="", undeclares it */
static int
isBinding(const xmlNs *ns) {
    if (ns == NULL)
        return(0);
    if (ns->href == NULL)
        return(0);
    return(ns->href[0] != 0);
}

/*
 * The nearest declaration of a prefix, NULL for the default namespace,
 * in nsDef on an element and then on each ancestor element, nearest
 * first as libxml2's xmlGetNsListSafe() takes them. Sets *decl to it,
 * which may undeclare the prefix, or to NULL if there is none. Counts
 * a step per element and per declaration visited. Returns 0, or -1
 * after recording LIMIT.
 */
static int
nearestDeclaration(xp3FuncCall *call, xmlNodePtr element,
                   const xmlChar *prefix, xmlNsPtr *decl) {
    xmlNodePtr cur;
    xmlNsPtr ns;

    *decl = NULL;
    for (cur = element; isElement(cur); cur = xp3NodeParent(cur)) {
        if (xp3FuncSteps(call, 1) < 0)
            return(-1);
        for (ns = cur->nsDef; ns != NULL; ns = ns->next) {
            if (xp3FuncSteps(call, 1) < 0)
                return(-1);
            if (xmlStrEqual(ns->prefix, prefix)) {
                *decl = ns;
                return(0);
            }
        }
    }
    return(0);
}

/*
 * Whether a declaration on an element or one of its ancestors puts its
 * prefix in scope there: it binds the prefix, and no nearer declaration
 * of the prefix shadows it. The xml prefix is left out, as it is always
 * in scope. Returns 1, 0, or -1 after recording LIMIT.
 */
static int
isInScope(xp3FuncCall *call, xmlNodePtr element, xmlNsPtr ns) {
    xmlNsPtr nearest;

    if (!isBinding(ns))
        return(0);
    if (xmlStrEqual(ns->prefix, BAD_CAST "xml"))
        return(0);
    if (nearestDeclaration(call, element, ns->prefix, &nearest) < 0)
        return(-1);
    return(nearest == ns);
}

/* Add a prefix to the result as an xs:string, "" for the default
 * namespace. Returns 0, or -1 after recording an error. */
static int
addPrefix(xp3FuncCall *call, xp3SeqBuilder *builder,
          const xmlChar *prefix) {
    xp3Atomic *atomic;
    size_t len;

    if (prefix == NULL)
        prefix = BAD_CAST "";
    len = strlen((const char *) prefix);
    if (xp3FuncStringFits(call, len) < 0)
        return(-1);
    if (xp3FuncBytes(call, len) < 0)
        return(-1);
    atomic = xp3AtomicNewString(XP3_TYPE_STRING, prefix, len);
    if (atomic == NULL) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    return(xp3FuncBuilderAdd(call, builder, xp3ItemFromAtomic(atomic)));
}

/**
 * fn:in-scope-prefixes (F&O 3.1, 10.2.6): the prefixes of the in-scope
 * namespaces of an element, "" for the default namespace. They are the
 * declarations on the element and its ancestor elements that no nearer
 * declaration of the same prefix shadows or undeclares, and xml, which
 * is always in scope. The order is implementation-dependent: here the
 * nearest element's declarations come first, each element's in the
 * order of its nsDef, and xml last.
 *
 * Each declaration is checked for shadowing by walking up from the
 * element again, which takes time quadratic in the number of
 * declarations, counted as steps, so the step limit bounds it.
 *
 * @param call   the call
 * @param args   the element, element()
 * @param count  1
 * @returns the xs:string values, or NULL on error
 */
xp3Value *
xp3FnInScopePrefixes(xp3FuncCall *call, xp3Value **args, int count) {
    xp3SeqBuilder builder;
    xmlNodePtr element;
    xmlNodePtr cur;
    xmlNsPtr ns;
    int ret;

    if (argNode(call, args, count, &element) < 0)
        return(NULL);
    xp3FuncBuilderInit(call, &builder);
    for (cur = element; isElement(cur); cur = xp3NodeParent(cur)) {
        if (xp3FuncSteps(call, 1) < 0)
            goto error;
        for (ns = cur->nsDef; ns != NULL; ns = ns->next) {
            if (xp3FuncSteps(call, 1) < 0)
                goto error;
            ret = isInScope(call, element, ns);
            if (ret < 0)
                goto error;
            if (ret == 0)
                continue;
            if (addPrefix(call, &builder, ns->prefix) < 0)
                goto error;
        }
    }
    if (addPrefix(call, &builder, BAD_CAST "xml") < 0)
        goto error;
    return(xp3FuncBuilderFinish(call, &builder));

error:
    xp3SeqBuilderClear(&builder);
    return(NULL);
}

/**
 * fn:namespace-uri-for-prefix (F&O 3.1, 10.2.5): the namespace URI a
 * prefix is bound to in the in-scope namespaces of an element. "" and
 * the empty sequence stand for the default namespace, and xml is
 * always bound. A prefix that is not bound, or whose nearest
 * declaration undeclares it, gives the empty sequence.
 *
 * @param call   the call
 * @param args   the prefix, xs:string?, and the element, element()
 * @param count  2
 * @returns an xs:anyURI or the empty sequence, or NULL on error
 */
xp3Value *
xp3FnNamespaceUriForPrefix(xp3FuncCall *call, xp3Value **args, int count) {
    const xmlChar *prefix = xp3FuncString(args[0]);
    const xmlChar *uri;
    xmlNodePtr element;

    (void) count;
    if (argNode(call, args + 1, 1, &element) < 0)
        return(NULL);
    if (xp3FuncInScopeNamespace(call, element, prefix, &uri) < 0)
        return(NULL);
    if (uri == NULL)
        return(xp3ValueEmpty());
    return(newString(call, XP3_TYPE_ANY_URI, uri));
}

/**
 * Find the URI a prefix is bound to in the in-scope namespaces of an
 * element, for fn:namespace-uri-for-prefix and fn:resolve-QName: the
 * nearest declaration of the prefix, unless it undeclares it, and the
 * xml namespace for xml, which is always bound.
 *
 * @param call     the call
 * @param element  the element
 * @param prefix   the prefix, NULL or "" for the default namespace
 * @param uri      set to the URI, borrowed from the tree or a constant,
 *                 or to NULL if the prefix is not bound
 * @returns 0, or -1 after recording LIMIT
 */
int
xp3FuncInScopeNamespace(xp3FuncCall *call, xmlNodePtr element,
                        const xmlChar *prefix, const xmlChar **uri) {
    xmlNsPtr decl;

    *uri = NULL;
    if (xmlStrEqual(prefix, BAD_CAST "xml")) {
        *uri = XML_XML_NAMESPACE;
        return(0);
    }

    /* libxml2 declares the default namespace with a NULL prefix */
    if ((prefix != NULL) && (prefix[0] == 0))
        prefix = NULL;
    if (nearestDeclaration(call, element, prefix, &decl) < 0)
        return(-1);
    if (isBinding(decl))
        *uri = decl->href;
    return(0);
}

/* The xml:lang attribute of an element, or NULL */
static xmlAttrPtr
langAttribute(xmlNodePtr element) {
    xmlAttrPtr attr;

    for (attr = element->properties; attr != NULL; attr = attr->next) {
        if (attr->ns == NULL)
            continue;
        if (!xmlStrEqual(attr->ns->href, XML_XML_NAMESPACE))
            continue;
        if (xmlStrEqual(attr->name, BAD_CAST "lang"))
            return(attr);
    }
    return(NULL);
}

/*
 * The nearest xml:lang attribute on the ancestor-or-self elements of a
 * node, starting at the node if it is an element and otherwise at its
 * parent, so an attribute starts at its own element. Sets *lang to it,
 * or to NULL if there is none. Counts a step per element visited.
 * Returns 0, or -1 after recording LIMIT.
 */
static int
nearestLang(xp3FuncCall *call, xmlNodePtr node, xmlAttrPtr *lang) {
    xmlNodePtr cur = node;

    *lang = NULL;
    if (!isElement(cur))
        cur = xp3NodeParent(cur);
    for (; isElement(cur); cur = xp3NodeParent(cur)) {
        if (xp3FuncSteps(call, 1) < 0)
            return(-1);
        *lang = langAttribute(cur);
        if (*lang != NULL)
            return(0);
    }
    return(0);
}

/* A byte with ASCII letters in lower case, and every other byte as it
 * is */
static int
asciiLower(xmlChar c) {
    if ((c >= 'A') && (c <= 'Z'))
        return(c - 'A' + 'a');
    return(c);
}

/*
 * Whether a language matches the one tested for, as F&O 3.1, 13.4
 * defines it: it is equal to it ignoring case, or it starts with it
 * ignoring case and the next character is "-". Case is folded for
 * ASCII letters only (doc/DESIGN.md 4.5).
 */
static int
langMatches(const xmlChar *lang, size_t langLen, const xmlChar *test,
            size_t testLen) {
    size_t i;

    if (langLen < testLen)
        return(0);
    for (i = 0; i < testLen; i++) {
        if (asciiLower(lang[i]) != asciiLower(test[i]))
            return(0);
    }
    if (langLen == testLen)
        return(1);
    return(lang[testLen] == '-');
}

/**
 * fn:lang#1 and #2 (F&O 3.1, 13.4): whether the language of a node,
 * given by the nearest xml:lang attribute on its ancestor-or-self
 * elements, is the one tested for or a sublanguage of it, ignoring
 * case. A node without such an attribute has no language and gives
 * false. The empty sequence tests for "".
 *
 * @param call   the call
 * @param args   the language, xs:string?, and the node, node()
 * @param count  1 for the context item as the node, or 2
 * @returns an xs:boolean, or NULL on error
 */
xp3Value *
xp3FnLang(xp3FuncCall *call, xp3Value **args, int count) {
    const xmlChar *test = xp3FuncString(args[0]);
    size_t testLen = strlen((const char *) test);
    xmlNodePtr node;
    xmlAttrPtr lang;
    xmlChar *value;
    size_t valueLen;
    xp3ErrCode err;
    int matches;
    int ret;

    if (count == 1)
        ret = argNode(call, NULL, 0, &node);
    else
        ret = argNode(call, args + 1, 1, &node);
    if (ret < 0)
        return(NULL);
    if (nearestLang(call, node, &lang) < 0)
        return(NULL);
    if (lang == NULL)
        return(xp3FuncAtomic(call, xp3AtomicNewBoolean(0)));

    err = xp3NodeStringValue((xmlNodePtr) lang, &value, &valueLen);
    if (err == XP3_ERR_LIMIT) {
        xp3FuncError(call, err, "the string value of a node is longer "
                     "than 2 GB");
        return(NULL);
    }
    if (err != XP3_ERR_OK) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(NULL);
    }
    if (xp3FuncBytes(call, (uint64_t) valueLen + testLen) < 0) {
        xmlFree(value);
        return(NULL);
    }
    matches = langMatches(value, valueLen, test, testLen);
    xmlFree(value);
    return(xp3FuncAtomic(call, xp3AtomicNewBoolean(matches)));
}

/*
 * Base and document URIs
 */

/*
 * The node whose base URI a node has in XDM: an element or a document
 * node itself, and a node of another kind its parent, or NULL if it
 * has none.
 */
static xmlNodePtr
baseNode(xmlNodePtr node) {
    xp3NodeKind kind = xp3NodeGetKind(node);

    if ((kind == XP3_NODE_ELEMENT) || (kind == XP3_NODE_DOCUMENT))
        return(node);
    return(xp3NodeParent(node));
}

/* Count a step per node from a node up to its root, the nodes whose
 * xml:base libxml2 may read. Returns 0, or -1 after recording LIMIT. */
static int
countBaseSteps(xp3FuncCall *call, xmlNodePtr node) {
    xmlNodePtr cur;

    for (cur = node; cur != NULL; cur = xp3NodeParent(cur)) {
        if (xp3FuncSteps(call, 1) < 0)
            return(-1);
    }
    return(0);
}

/*
 * The base URI libxml2 gives a node: its xml:base and those of its
 * ancestors, each resolved against the next one up, and then against
 * the URL of the document. Sets *base to it, to be freed, or to NULL
 * if there is none or a URI can't be resolved. Returns 0, or -1 if
 * memory ran out.
 *
 * Only xmlNodeGetBaseSafe(), from libxml2 2.13 on, tells a failed
 * allocation from a node without a base. xmlNodeGetBase() returns NULL
 * for both, so with an older libxml2 a failed allocation here gives
 * the empty sequence instead of NO_MEMORY.
 */
static int
libxmlBase(xmlNodePtr node, xmlChar **base) {
#if LIBXML_VERSION >= 21300
    if (xmlNodeGetBaseSafe(node->doc, node, base) < 0)
        return(-1);
#else
    *base = xmlNodeGetBase(node->doc, node);
#endif
    return(0);
}

/**
 * fn:base-uri#0 and #1 (F&O 3.1, 2.5): the base URI of a node, as
 * libxml2 computes it from xml:base and the URL of the document, and
 * returns it, also when it is a relative file path (doc/DESIGN.md
 * 4.5). Attributes, text nodes, comments and processing instructions
 * have the base URI of their parent, and without a parent none. A node
 * without a base URI and the empty sequence give the empty sequence.
 *
 * @param call   the call
 * @param args   the node, node()?
 * @param count  0 or 1
 * @returns an xs:anyURI or the empty sequence, or NULL on error
 */
xp3Value *
xp3FnBaseUri(xp3FuncCall *call, xp3Value **args, int count) {
    xmlNodePtr node;
    xp3Value *result;
    xmlChar *base;
    int ret = argNode(call, args, count, &node);

    if (ret < 0)
        return(NULL);
    if (ret == 0)
        return(xp3ValueEmpty());
    node = baseNode(node);
    if (node == NULL)
        return(xp3ValueEmpty());
    if (countBaseSteps(call, node) < 0)
        return(NULL);
    if (libxmlBase(node, &base) < 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(NULL);
    }
    if (base == NULL)
        return(xp3ValueEmpty());
    result = newString(call, XP3_TYPE_ANY_URI, base);
    xmlFree(base);
    return(result);
}

/* Whether a node is a libxml2 document, which has a URL. A document
 * fragment is a document node in XDM too, but has none. */
static int
isLibxmlDocument(const xmlNode *node) {
    return((node->type == XML_DOCUMENT_NODE) ||
           (node->type == XML_HTML_DOCUMENT_NODE));
}

/**
 * fn:document-uri#0 and #1 (F&O 3.1, 2.6): the URL libxml2 keeps for a
 * document, as it is, also when it is a relative file path
 * (doc/DESIGN.md 4.5). Other nodes, a document without a URL and the
 * empty sequence give the empty sequence, and so does a document the
 * library built, whose URL holds only its base URI (doc/DESIGN.md
 * 4.6).
 *
 * @param call   the call
 * @param args   the node, node()?
 * @param count  0 or 1
 * @returns an xs:anyURI or the empty sequence, or NULL on error
 */
xp3Value *
xp3FnDocumentUri(xp3FuncCall *call, xp3Value **args, int count) {
    xmlNodePtr node;
    xmlDocPtr doc;
    int ret = argNode(call, args, count, &node);

    if (ret < 0)
        return(NULL);
    if ((ret == 0) || (!isLibxmlDocument(node)))
        return(xp3ValueEmpty());
    if (xp3TreeOf(node) != NULL)
        return(xp3ValueEmpty());
    doc = (xmlDocPtr) node;
    if (doc->URL == NULL)
        return(xp3ValueEmpty());
    return(newString(call, XP3_TYPE_ANY_URI, doc->URL));
}

/**
 * fn:nilled#0 and #1 (F&O 3.1, 2.2): false for an element, since no
 * document is validated against a schema, so no element is nilled; the
 * empty sequence for other nodes and the empty sequence.
 *
 * @param call   the call
 * @param args   the node, node()?
 * @param count  0 or 1
 * @returns an xs:boolean or the empty sequence, or NULL on error
 */
xp3Value *
xp3FnNilled(xp3FuncCall *call, xp3Value **args, int count) {
    xmlNodePtr node;
    int ret = argNode(call, args, count, &node);

    if (ret < 0)
        return(NULL);
    if ((ret == 0) || !isElement(node))
        return(xp3ValueEmpty());
    return(xp3FuncAtomic(call, xp3AtomicNewBoolean(0)));
}

/*
 * Node identifiers
 */

/* Room for "id" and the digits of any size_t */
#define XP3_ID_SIZE 32

/**
 * fn:generate-id#0 and #1 (F&O 3.1, 14.5.4): a string that identifies
 * a node, "id" and its position in the document order of the
 * evaluation, counted from 1. Nodes of all trees have different
 * positions, so the same node gives the same id and different nodes
 * different ones. In an evaluation of nodes of one tree, the ids
 * depend neither on the order of the calls nor on optimizing; with
 * several trees, they depend on the order the trees were first indexed
 * in, as document order between trees does.
 * The ids are ASCII names, as F&O requires, and don't depend on
 * addresses (doc/DESIGN.md 4.5). The empty sequence gives "".
 *
 * @param call   the call
 * @param args   the node, node()?
 * @param count  0 or 1
 * @returns an xs:string, or NULL on error
 */
xp3Value *
xp3FnGenerateId(xp3FuncCall *call, xp3Value **args, int count) {
    char id[XP3_ID_SIZE];
    xmlNodePtr node;
    size_t position;
    int ret = argNode(call, args, count, &node);

    if (ret < 0)
        return(NULL);
    if (ret == 0)
        return(newString(call, XP3_TYPE_STRING, NULL));
    if (xp3FuncNodePosition(call, node, &position) < 0)
        return(NULL);
    snprintf(id, sizeof(id), "id%zu", position + 1);
    return(newString(call, XP3_TYPE_STRING, BAD_CAST id));
}

/*
 * IDs and references (F&O 3.1, 14.5.1 to 14.5.3). Without schema
 * types, IDs and IDREFs are what libxml2 knows of: xml:id attributes,
 * and attributes that a DTD declares as ID, IDREF or IDREFS. No element
 * has the is-id property, so fn:element-with-id is fn:id.
 */

/* Whether a byte is XML whitespace, which separates the tokens of
 * IDREFS */
static int
isXmlSpace(xmlChar c) {
    return((c == ' ') || (c == '\t') || (c == '\n') || (c == '\r'));
}

/*
 * The next token of a string separated by whitespace, which the string
 * is changed to end with a NUL. *cur is where to look from and is moved
 * past the token. Returns the token, or NULL if there is none left.
 */
static xmlChar *
nextToken(xmlChar **cur) {
    xmlChar *start = *cur;
    xmlChar *end;

    while (isXmlSpace(*start))
        start++;
    if (*start == 0) {
        *cur = start;
        return(NULL);
    }
    end = start;
    while ((*end != 0) && !isXmlSpace(*end))
        end++;
    if (*end != 0) {
        *end = 0;
        end++;
    }
    *cur = end;
    return(start);
}

/*
 * The node an ID function works in: its node() argument, or the context
 * item for the form without one. Returns it, or NULL after recording an
 * error.
 */
static xmlNodePtr
idNode(xp3FuncCall *call, xp3Value **args, int count) {
    xmlNodePtr node;
    int ret;

    if (count == 1)
        ret = argNode(call, NULL, 0, &node);
    else
        ret = argNode(call, args + 1, 1, &node);
    /* A node() argument is never the empty sequence */
    if (ret <= 0)
        return(NULL);
    return(node);
}

/*
 * The root of the tree of a node, which must be a document node
 * [err:FODC0001]. Counts a step per ancestor. Returns the root, or NULL
 * after recording an error.
 */
static xmlNodePtr
documentRoot(xp3FuncCall *call, xmlNodePtr node) {
    xmlNodePtr root = node;
    xmlNodePtr parent;

    for (parent = xp3NodeParent(node); parent != NULL;
         parent = xp3NodeParent(parent)) {
        if (xp3FuncSteps(call, 1) < 0)
            return(NULL);
        root = parent;
    }
    if (xp3NodeGetKind(root) != XP3_NODE_DOCUMENT) {
        xp3FuncError(call, XP3_ERR_FODC0001, "the node is in a tree whose "
                     "root is not a document node");
        return(NULL);
    }
    return(root);
}

/*
 * The element with an ID in the tree below a document node, from
 * libxml2's ID table (xmlGetID()). The table holds the xml:id
 * attributes and the attributes a DTD declares as ID that libxml2 has
 * registered: the parser registers them, and so do xmlNewNsProp() and
 * xmlSetNsProp() on an element already in the document. With the same
 * ID twice it keeps the first one registered, which for a parsed
 * document is the first in document order. An entry whose element is
 * not in this tree, as after xmlUnlinkNode(), is ignored. Counts a step
 * per ancestor of the element. Sets *element to it or to NULL. Returns
 * 0, or -1 after recording LIMIT.
 */
static int
elementWithId(xp3FuncCall *call, xmlNodePtr root, const xmlChar *id,
              xmlNodePtr *element) {
    xmlAttrPtr attr;
    xmlNodePtr candidate;
    xmlNodePtr cur;

    *element = NULL;
    if (root->doc == NULL)
        return(0);
    /* A document parsed by a streaming reader has entries without an
     * attribute, for which xmlGetID() returns the document */
    attr = xmlGetID(root->doc, id);
    if ((attr == NULL) || (attr->type != XML_ATTRIBUTE_NODE))
        return(0);
    candidate = attr->parent;
    if ((candidate == NULL) || !isElement(candidate))
        return(0);
    cur = candidate;
    while ((cur != NULL) && (cur != root)) {
        if (xp3FuncSteps(call, 1) < 0)
            return(-1);
        cur = xp3NodeParent(cur);
    }
    if (cur == root)
        *element = candidate;
    return(0);
}

/*
 * Add the elements with the IDs in one argument string, a list of
 * IDREFs separated by whitespace. A token that is not an NCName can't
 * be an ID and is skipped. Returns 0, or -1 after recording an error.
 */
static int
addElementsWithIds(xp3FuncCall *call, xp3SeqBuilder *builder,
                   xmlNodePtr root, const xmlChar *idrefs) {
    xmlChar *copy;
    xmlChar *cur;
    int ret = 0;

    if (xp3FuncBytes(call, strlen((const char *) idrefs)) < 0)
        return(-1);
    copy = xmlStrdup(idrefs);
    if (copy == NULL) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    cur = copy;
    for (;;) {
        xmlChar *token = nextToken(&cur);
        xmlNodePtr element;

        if (token == NULL)
            break;
        if (xp3FuncSteps(call, 1) < 0) {
            ret = -1;
            break;
        }
        if (!xp3IsNCName(token))
            continue;
        if (elementWithId(call, root, token, &element) < 0) {
            ret = -1;
            break;
        }
        if (element == NULL)
            continue;
        if (xp3FuncBuilderAdd(call, builder, xp3ItemFromNode(element)) < 0) {
            ret = -1;
            break;
        }
    }
    xmlFree(copy);
    return(ret);
}

/**
 * fn:id#1 and #2 (F&O 3.1, 14.5.1), and fn:element-with-id#1 and #2
 * (14.5.2), which are the same here: the elements of the document of
 * the node (the context item for #1) with an ID that is one of the
 * IDREFs in the argument strings, split at whitespace, in document
 * order without duplicates. A token that is not an NCName is skipped,
 * and an ID that no element has is no error. Errors: FODC0001 if the
 * root of the node's tree is not a document node, and for #1 XPDY0002
 * without a context item and XPTY0004 if it is not a node.
 *
 * @param call   the call
 * @param args   the IDREFs (xs:string*) and the node (node())
 * @param count  1 or 2
 * @returns the elements, or NULL on error
 */
xp3Value *
xp3FnId(xp3FuncCall *call, xp3Value **args, int count) {
    xp3SeqBuilder builder;
    xmlNodePtr node;
    xmlNodePtr root;
    xp3Iter iter;
    xp3Item item;
    int found;

    node = idNode(call, args, count);
    if (node == NULL)
        return(NULL);
    root = documentRoot(call, node);
    if (root == NULL)
        return(NULL);

    xp3FuncBuilderInit(call, &builder);
    xp3IterInit(&iter, args[0]);
    while ((found = xp3IterNext(&iter, &item)) > 0) {
        int ret;

        /* Converted to xs:string: atomic values only */
        ret = addElementsWithIds(call, &builder, root, item.u.atomic->u.str);
        xp3ItemUnref(item);
        if (ret < 0)
            goto error;
    }
    if (found < 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        goto error;
    }
    if (xp3FuncSortNodes(call, &builder) < 0)
        goto error;
    return(xp3FuncBuilderFinish(call, &builder));

error:
    xp3SeqBuilderClear(&builder);
    return(NULL);
}

/*
 * Whether a DTD of a document declares an attribute of an element as
 * IDREF or IDREFS. The declaration is looked up by the qualified name
 * of the element, in the internal subset and then the external one,
 * as xmlIsID() looks up ID. xmlIsRef() would do this, but it is
 * deprecated, and it ignores the prefix of the element. Returns 1, 0,
 * or -1 if memory ran out.
 */
static int
isRefAttribute(xmlDocPtr doc, xmlNodePtr element, xmlAttrPtr attr) {
    xmlChar buf[50];
    const xmlChar *elementName = element->name;
    const xmlChar *attrPrefix = NULL;
    xmlChar *built = NULL;
    xmlAttributePtr decl = NULL;

    if ((element->ns != NULL) && (element->ns->prefix != NULL)) {
        built = xmlBuildQName(element->name, element->ns->prefix, buf,
                              sizeof(buf));
        if (built == NULL)
            return(-1);
        elementName = built;
    }
    if (attr->ns != NULL)
        attrPrefix = attr->ns->prefix;
    if (doc->intSubset != NULL)
        decl = xmlGetDtdQAttrDesc(doc->intSubset, elementName, attr->name,
                                  attrPrefix);
    if ((decl == NULL) && (doc->extSubset != NULL))
        decl = xmlGetDtdQAttrDesc(doc->extSubset, elementName, attr->name,
                                  attrPrefix);
    if ((built != NULL) && (built != buf))
        xmlFree(built);
    if (decl == NULL)
        return(0);
    return((decl->atype == XML_ATTRIBUTE_IDREF) ||
           (decl->atype == XML_ATTRIBUTE_IDREFS));
}

/* The IDs fn:idref looks for, sorted for bsearch() */
typedef struct {
    /* Borrowed from the argument. Passed as (void *): MSVC warns
     * when a pointer to const pointers becomes void * */
    const xmlChar **ids;
    size_t count;
} xp3IdSet;

static int
compareIds(const void *first, const void *second) {
    const xmlChar *const *id1 = first;
    const xmlChar *const *id2 = second;

    return(strcmp((const char *) *id1, (const char *) *id2));
}

/*
 * The candidate IDs of fn:idref: the argument strings that are NCNames,
 * sorted. Returns 0, or -1 after recording an error. The caller frees
 * set->ids.
 */
static int
collectIds(xp3FuncCall *call, const xp3Value *arg, xp3IdSet *set) {
    uint64_t length = xp3ValueCount(arg);
    xp3Iter iter;
    xp3Item item;
    int found;

    set->ids = NULL;
    set->count = 0;
    if (length == 0)
        return(0);
    if (length > SIZE_MAX / sizeof(const xmlChar *)) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    set->ids = xmlMalloc((size_t) length * sizeof(const xmlChar *));
    if (set->ids == NULL) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    xp3IterInit(&iter, arg);
    while ((found = xp3IterNext(&iter, &item)) > 0) {
        /* Converted to xs:string; the argument keeps the string */
        const xmlChar *str = item.u.atomic->u.str;

        xp3ItemUnref(item);
        if (xp3FuncSteps(call, 1) < 0)
            return(-1);
        if (xp3FuncBytes(call, strlen((const char *) str)) < 0)
            return(-1);
        if (xp3IsNCName(str))
            set->ids[set->count++] = str;
    }
    if (found < 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    qsort((void *) set->ids, set->count, sizeof(const xmlChar *), compareIds);
    return(0);
}

/*
 * Whether the value of an IDREF or IDREFS attribute has one of the
 * IDs among its tokens. Counts the bytes read and a step per token.
 * Returns 1, 0, or -1 after recording an error.
 */
static int
refersToId(xp3FuncCall *call, xmlAttrPtr attr, const xp3IdSet *set) {
    xmlChar *value;
    xmlChar *cur;
    size_t len;
    xp3ErrCode err;
    int ret = 0;

    err = xp3NodeStringValue((xmlNodePtr) attr, &value, &len);
    if (err == XP3_ERR_LIMIT) {
        xp3FuncError(call, err, "the string value of a node is longer "
                     "than 2 GB");
        return(-1);
    }
    if (err != XP3_ERR_OK) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    if (xp3FuncBytes(call, len) < 0) {
        xmlFree(value);
        return(-1);
    }
    cur = value;
    for (;;) {
        xmlChar *token = nextToken(&cur);

        if (token == NULL)
            break;
        if (xp3FuncSteps(call, 1) < 0) {
            ret = -1;
            break;
        }
        if (bsearch(&token, set->ids, set->count, sizeof(const xmlChar *),
                    compareIds) != NULL) {
            ret = 1;
            break;
        }
    }
    xmlFree(value);
    return(ret);
}

/*
 * Add the IDREF and IDREFS attributes of an element that refer to one
 * of the IDs. Returns 0, or -1 after recording an error.
 */
static int
addReferringAttributes(xp3FuncCall *call, xp3SeqBuilder *builder,
                       xmlDocPtr doc, xmlNodePtr element,
                       const xp3IdSet *set) {
    xmlNodePtr attr;

    for (attr = xp3AxisNext(XP3_AXIS_ATTRIBUTE, element, NULL);
         attr != NULL;
         attr = xp3AxisNext(XP3_AXIS_ATTRIBUTE, element, attr)) {
        int ret;

        if (xp3FuncSteps(call, 1) < 0)
            return(-1);
        ret = isRefAttribute(doc, element, (xmlAttrPtr) attr);
        if (ret < 0) {
            xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
            return(-1);
        }
        if (ret == 0)
            continue;
        ret = refersToId(call, (xmlAttrPtr) attr, set);
        if (ret < 0)
            return(-1);
        if (ret == 0)
            continue;
        if (xp3FuncBuilderAdd(call, builder, xp3ItemFromNode(attr)) < 0)
            return(-1);
    }
    return(0);
}

/* Whether references can be found in a document at all: it is not an
 * HTML document and it has a DTD */
static int
hasRefDeclarations(const xmlDoc *doc) {
    if (doc == NULL)
        return(0);
    if (doc->type == XML_HTML_DOCUMENT_NODE)
        return(0);
    return((doc->intSubset != NULL) || (doc->extSubset != NULL));
}

/**
 * fn:idref#1 and #2 (F&O 3.1, 14.5.3): the attributes of the document
 * of the node (the context item for #1) that a DTD declares as IDREF
 * or IDREFS and whose value has one of the argument strings among its
 * tokens, in document order without duplicates. An argument string
 * that is not an NCName can't be an ID and is skipped. Without schema
 * types no element is an IDREF, and without a DTD the result is
 * empty.
 *
 * libxml2's table of references (xmlGetRefs()) is not used: it is
 * deprecated, it is keyed by the whole value of an IDREFS attribute,
 * not by each IDREF in it, and the tree API never updates it. Instead
 * the elements of the document are scanned in document order, a step
 * per element and per attribute, so the step limit bounds the scan.
 * Errors as for fn:id.
 *
 * @param call   the call
 * @param args   the IDs (xs:string*) and the node (node())
 * @param count  1 or 2
 * @returns the attributes, or NULL on error
 */
xp3Value *
xp3FnIdref(xp3FuncCall *call, xp3Value **args, int count) {
    xp3SeqBuilder builder;
    xp3IdSet set;
    xmlNodePtr node;
    xmlNodePtr root;
    xmlNodePtr cur;

    node = idNode(call, args, count);
    if (node == NULL)
        return(NULL);
    root = documentRoot(call, node);
    if (root == NULL)
        return(NULL);
    if (!hasRefDeclarations(root->doc))
        return(xp3ValueEmpty());
    if (collectIds(call, args[0], &set) < 0) {
        xmlFree((void *) set.ids);
        return(NULL);
    }
    if (set.count == 0) {
        xmlFree((void *) set.ids);
        return(xp3ValueEmpty());
    }

    xp3FuncBuilderInit(call, &builder);
    for (cur = xp3AxisNext(XP3_AXIS_DESCENDANT, root, NULL); cur != NULL;
         cur = xp3AxisNext(XP3_AXIS_DESCENDANT, root, cur)) {
        if (xp3FuncSteps(call, 1) < 0)
            goto error;
        if (!isElement(cur))
            continue;
        if (addReferringAttributes(call, &builder, root->doc, cur,
                                   &set) < 0)
            goto error;
    }
    xmlFree((void *) set.ids);
    /* The scan visits each attribute once, in document order */
    return(xp3FuncBuilderFinish(call, &builder));

error:
    xmlFree((void *) set.ids);
    xp3SeqBuilderClear(&builder);
    return(NULL);
}
