/*
 * xp3fnqname.c: the functions on QNames
 *
 * Implementations of the QName functions of F&O 3.1,
 * https://www.w3.org/TR/2017/REC-xpath-functions-31-20170321/, bound
 * to their signatures in xp3func.c: fn:resolve-QName and fn:QName
 * (10.1), and fn:prefix-from-QName, fn:local-name-from-QName and
 * fn:namespace-uri-from-QName (10.2). The evaluator has applied the
 * function conversion rules to the arguments already, so an xs:QName?
 * argument is the empty sequence or one xs:QName.
 *
 * op:QName-equal (10.2.1) is the comparison of xp3ops.c, and so is the
 * cast to xs:QName, which resolves prefixes with the namespaces of the
 * expression; fn:resolve-QName takes those of an element instead, as
 * xp3fnnode.c reads them.
 *
 * Every call counts the bytes of the strings it reads and makes, as
 * the string functions do.
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <string.h>

#include <libxml/tree.h>
#include <libxml/xmlmemory.h>
#include <libxml/xmlstring.h>

#include "private/xp3error.h"
#include "private/xp3func.h"
#include "private/xp3ops.h"
#include "private/xp3types.h"
#include "private/xp3value.h"

/*
 * Helpers
 */

static int
isSpace(int c) {
    return((c == ' ') || (c == '\t') || (c == '\n') || (c == '\r'));
}

/* A copy without leading and trailing whitespace, or NULL if memory
 * allocation failed */
static xmlChar *
trimSpace(const xmlChar *str) {
    xmlChar *copy;
    size_t len;

    while (isSpace(*str))
        str++;
    len = strlen((const char *) str);
    while ((len > 0) && isSpace(str[len - 1]))
        len--;
    copy = xmlMalloc(len + 1);
    if (copy == NULL)
        return(NULL);
    memcpy(copy, str, len);
    copy[len] = 0;
    return(copy);
}

/* The value of an xs:QName? argument: borrowed, or NULL for the empty
 * sequence */
static const xp3Atomic *
argQName(const xp3Value *value) {
    if (xp3ValueCount(value) == 0)
        return(NULL);
    return(value->u.single.u.atomic);
}

/* A string-like result, checked against the byte limit of a fold and
 * counted as made */
static xp3Value *
newString(xp3FuncCall *call, xp3TypeId type, const xmlChar *str) {
    size_t len = strlen((const char *) str);

    if (xp3FuncStringFits(call, len) < 0)
        return(NULL);
    if (xp3FuncBytes(call, len) < 0)
        return(NULL);
    return(xp3FuncAtomic(call, xp3AtomicNewString(type, str, len)));
}

/* A QName result, checked and counted as newString() does with its
 * parts together */
static xp3Value *
newQName(xp3FuncCall *call, const xmlChar *uri, const xmlChar *prefix,
         const xmlChar *local) {
    size_t len = strlen((const char *) local);

    if (uri != NULL)
        len += strlen((const char *) uri);
    if (prefix != NULL)
        len += strlen((const char *) prefix);
    if (xp3FuncStringFits(call, len) < 0)
        return(NULL);
    if (xp3FuncBytes(call, len) < 0)
        return(NULL);
    return(xp3FuncAtomic(call, xp3AtomicNewQName(uri, prefix, local)));
}

/*
 * Split the lexical QName of an argument. Returns 0, or -1 after
 * recording FOCA0002 for a string that is not a lexical QName (F&O
 * 3.1, 10.1.1 and 10.1.2), or NO_MEMORY.
 */
static int
parseArgument(xp3FuncCall *call, const xmlChar *str, xp3LexicalQName *qname) {
    xp3ErrCode err = xp3ParseLexicalQName(str, qname);

    if (err == XP3_ERR_OK)
        return(0);
    if (err == XP3_ERR_NO_MEMORY)
        xp3FuncError(call, err, NULL);
    else
        xp3FuncError(call, XP3_ERR_FOCA0002, "\"%.40s\" is not a lexical "
                     "QName", (const char *) str);
    return(-1);
}

/*
 * Functions to create a QName (F&O 3.1, 10.1)
 */

/**
 * fn:resolve-QName (F&O 3.1, 10.1.1): a lexical QName whose prefix, or
 * the default namespace if it has none, is resolved with the in-scope
 * namespaces of an element. The value keeps the prefix.
 *
 * @param call   the call
 * @param args   the lexical QName, xs:string?, and the element,
 *               element()
 * @param count  2
 * @returns an xs:QName or the empty sequence, or NULL after recording
 *          FOCA0002 for a string that is not a lexical QName, FONS0004
 *          for a prefix that is not in scope, LIMIT or NO_MEMORY
 */
xp3Value *
xp3FnResolveQName(xp3FuncCall *call, xp3Value **args, int count) {
    const xmlChar *lexical;
    const xmlChar *uri;
    xp3LexicalQName qname;
    xmlNodePtr element;
    xp3Value *result = NULL;
    xp3Item item;

    (void) count;
    if (xp3ValueCount(args[0]) == 0)
        return(xp3ValueEmpty());
    lexical = xp3FuncString(args[0]);
    if (xp3FuncBytes(call, strlen((const char *) lexical)) < 0)
        return(NULL);
    if (xp3ValueItemAt(args[1], 0, &item) <= 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(NULL);
    }
    /* The argument keeps the node's tree */
    xp3ItemUnref(item);
    element = item.u.node;

    if (parseArgument(call, lexical, &qname) < 0)
        return(NULL);
    if (xp3FuncInScopeNamespace(call, element, qname.prefix, &uri) < 0)
        goto done;
    if ((qname.prefix != NULL) && (uri == NULL)) {
        xp3FuncError(call, XP3_ERR_FONS0004, "the prefix '%.40s' is not in "
                     "scope on the element", (const char *) qname.prefix);
        goto done;
    }
    result = newQName(call, uri, qname.prefix, qname.local);

done:
    xp3LexicalQNameClear(&qname);
    return(result);
}

/**
 * fn:QName (F&O 3.1, 10.1.2): a QName of a namespace URI and a lexical
 * QName, whose prefix it keeps. The empty sequence or a zero-length
 * URI stands for no namespace, which a name with a prefix can't be in.
 * Leading and trailing whitespace is stripped from both arguments, as
 * 10.1 says of the string arguments of these functions. The URI is
 * not checked: F&O allows FOCA0002 for an invalid one, and doesn't
 * require it.
 *
 * @param call   the call
 * @param args   the URI, xs:string?, and the lexical QName, xs:string
 * @param count  2
 * @returns the xs:QName, or NULL after recording FOCA0002, LIMIT or
 *          NO_MEMORY
 */
xp3Value *
xp3FnQName(xp3FuncCall *call, xp3Value **args, int count) {
    const xmlChar *uriArg = xp3FuncString(args[0]);
    const xmlChar *lexical = xp3FuncString(args[1]);
    size_t len = strlen((const char *) uriArg) +
                 strlen((const char *) lexical);
    xp3LexicalQName qname;
    xp3Value *result = NULL;
    xmlChar *uri;

    (void) count;
    if (xp3FuncBytes(call, len) < 0)
        return(NULL);
    if (parseArgument(call, lexical, &qname) < 0)
        return(NULL);
    uri = trimSpace(uriArg);
    if (uri == NULL) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        goto done;
    }
    if ((uri[0] == 0) && (qname.prefix != NULL)) {
        xp3FuncError(call, XP3_ERR_FOCA0002, "the QName \"%.40s\" has a "
                     "prefix but no namespace URI", (const char *) lexical);
        goto done;
    }
    result = newQName(call, uri, qname.prefix, qname.local);

done:
    xmlFree(uri);
    xp3LexicalQNameClear(&qname);
    return(result);
}

/*
 * The parts of a QName (F&O 3.1, 10.2)
 */

/**
 * fn:prefix-from-QName (F&O 3.1, 10.2.2): the prefix of a QName as an
 * xs:NCName, or the empty sequence if it has none.
 *
 * @param call   the call
 * @param args   the QName, xs:QName?
 * @param count  1
 * @returns the xs:NCName or the empty sequence, or NULL on error
 */
xp3Value *
xp3FnPrefixFromQName(xp3FuncCall *call, xp3Value **args, int count) {
    const xp3Atomic *qname = argQName(args[0]);

    (void) count;
    if ((qname == NULL) || (qname->u.qname.prefix == NULL))
        return(xp3ValueEmpty());
    return(newString(call, XP3_TYPE_NCNAME, qname->u.qname.prefix));
}

/**
 * fn:local-name-from-QName (F&O 3.1, 10.2.3): the local part of a
 * QName as an xs:NCName.
 *
 * @param call   the call
 * @param args   the QName, xs:QName?
 * @param count  1
 * @returns the xs:NCName or the empty sequence, or NULL on error
 */
xp3Value *
xp3FnLocalNameFromQName(xp3FuncCall *call, xp3Value **args, int count) {
    const xp3Atomic *qname = argQName(args[0]);

    (void) count;
    if (qname == NULL)
        return(xp3ValueEmpty());
    return(newString(call, XP3_TYPE_NCNAME, qname->u.qname.local));
}

/**
 * fn:namespace-uri-from-QName (F&O 3.1, 10.2.4): the namespace URI of
 * a QName as an xs:anyURI, the zero-length one for no namespace.
 *
 * @param call   the call
 * @param args   the QName, xs:QName?
 * @param count  1
 * @returns the xs:anyURI or the empty sequence, or NULL on error
 */
xp3Value *
xp3FnNamespaceUriFromQName(xp3FuncCall *call, xp3Value **args, int count) {
    const xp3Atomic *qname = argQName(args[0]);
    const xmlChar *uri;

    (void) count;
    if (qname == NULL)
        return(xp3ValueEmpty());
    uri = qname->u.qname.uri;
    if (uri == NULL)
        uri = BAD_CAST "";
    return(newString(call, XP3_TYPE_ANY_URI, uri));
}
