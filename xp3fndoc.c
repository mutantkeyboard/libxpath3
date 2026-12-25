/*
 * xp3fndoc.c: fn:doc, fn:doc-available, fn:collection and
 * fn:uri-collection
 *
 * Implementations of the functions of F&O 3.1, 14.6.1 to 14.6.4,
 * https://www.w3.org/TR/2017/REC-xpath-functions-31-20170321/, bound
 * to their signatures in xp3func.c.
 *
 * The library reads no file and opens no connection: fn:doc gets its
 * documents from the resolver of the dynamic context
 * (xp3SetDocumentResolver()), and without one there are none. The
 * argument is resolved against the static base URI with libxml2, as
 * fn:resolve-uri resolves it (xp3fnstring.c), and has no document if
 * the result isn't absolute. Each evaluation keeps a
 * table of the absolute URIs it asked the resolver for, with the
 * answers, so a URI gives the same document node, or none, for the
 * whole evaluation, as 14.6.1 requires, and the resolver is called
 * once per URI. The documents belong to the application.
 *
 * There is no collection resolver: fn:collection and
 * fn:uri-collection always raise an error.
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <string.h>

#include <libxml/hash.h>
#include <libxml/tree.h>
#include <libxml/uri.h>
#include <libxml/xmlmemory.h>
#include <libxml/xmlstring.h>

#include "private/xp3context.h"
#include "private/xp3func.h"
#include "private/xp3value.h"

/*
 * The documents of an evaluation
 */

struct _xp3DocCache {
    xp3DocumentResolver resolver;
    void *userData;
    xmlHashTablePtr docs;       /* absolute URI -> its xmlDocPtr, or the
                                 * table itself for a URI the resolver
                                 * had no document for */
};

/**
 * Create the table of documents of an evaluation.
 *
 * @param resolver  the resolver of the dynamic context
 * @param userData  passed to the resolver
 * @returns the table, or NULL if memory allocation failed
 */
xp3DocCache *
xp3DocCacheNew(xp3DocumentResolver resolver, void *userData) {
    xp3DocCache *cache = xmlMalloc(sizeof(*cache));

    if (cache == NULL)
        return(NULL);
    memset(cache, 0, sizeof(*cache));
    cache->resolver = resolver;
    cache->userData = userData;
    cache->docs = xp3HashCreate();
    if (cache->docs == NULL) {
        xmlFree(cache);
        return(NULL);
    }
    return(cache);
}

/**
 * Free the table of documents of an evaluation. The documents are not
 * touched: they belong to the application.
 *
 * @param cache  the table, may be NULL
 */
void
xp3DocCacheFree(xp3DocCache *cache) {
    if (cache == NULL)
        return;
    xmlHashFree(cache->docs, NULL);
    xmlFree(cache);
}

/*
 * The document for an absolute URI: the answer the table keeps, or the
 * resolver's, which the table keeps from then on, also when it is
 * NULL. Sets *doc to the document, or to NULL if there is none, also
 * without a resolver. Returns 0, or -1 after recording LIMIT or
 * NO_MEMORY.
 */
static int
documentFor(xp3FuncCall *call, const xmlChar *uri, xmlDocPtr *doc) {
    xp3DocCache *cache;
    xmlDocPtr answer;
    void *found;
    void *kept;

    *doc = NULL;
    if (xp3FuncDocCache(call, &cache) < 0)
        return(-1);
    if (cache == NULL)
        return(0);

    found = xmlHashLookup(cache->docs, uri);
    if (found == cache)
        return(0);
    if (found != NULL) {
        *doc = found;
        return(0);
    }

    if (xmlHashSize(cache->docs) >= XP3_MAX_DOC_URIS) {
        xp3FuncError(call, XP3_ERR_LIMIT, "the evaluation would ask for "
                     "more than %d document URIs", XP3_MAX_DOC_URIS);
        return(-1);
    }
    if (xp3FuncSteps(call, XP3_DOC_RESOLVER_STEPS) < 0)
        return(-1);
    answer = cache->resolver(uri, cache->userData);
    kept = answer;
    if (answer == NULL)
        kept = cache;
    if (xmlHashAddEntry(cache->docs, uri, kept) < 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    *doc = answer;
    return(0);
}

/*
 * URIs
 */

/* What became of the argument of fn:doc or fn:doc-available */
typedef enum {
    XP3_DOC_URI_ABSOLUTE = 0,   /* an absolute URI, to ask for */
    XP3_DOC_URI_INVALID,        /* not a URI reference */
    XP3_DOC_URI_NO_BASE,        /* relative, without a static base
                                 * URI */
    XP3_DOC_URI_UNRESOLVED,     /* relative, and libxml2 can't resolve
                                 * it against the static base URI, or
                                 * the result is not absolute */
    XP3_DOC_URI_ERROR           /* an error is recorded */
} xp3DocUri;

/*
 * Resolve a relative reference against the static base URI with
 * libxml2, as xp3UriBuild() does, but not against a base that is not
 * hierarchical, such as urn:x:y or mailto:a@example.com, which
 * xp3SetBaseURI() takes and fn:resolve-uri rejects (FORG0002). From
 * 2.13 on, libxml2 resolves against a base without "://" as against a
 * file path, which gives the base for the empty reference, fragment
 * identifier included, and leaves any other reference as it is, while
 * older versions build URIs such as urn:a.xml and urn:x%3Ay. Here the
 * empty reference gives the base, and any other reference is not
 * resolved, on every version. Returns as xp3UriBuild() does.
 */
static int
resolveAgainstBase(const xmlChar *arg, const xmlChar *base,
                   xmlChar **uri) {
    xmlURIPtr parsed;
    int hierarchical;
    int ret;

    *uri = NULL;
    ret = xp3UriParse(base, &parsed);
    if (ret != 0)
        return(ret);
    hierarchical = (parsed->scheme != NULL) &&
                   xp3UriIsHierarchical(base, parsed->scheme);
    xmlFreeURI(parsed);
    if (hierarchical)
        return(xp3UriBuild(arg, base, uri));
    if (arg[0] != 0)
        return(1);
    *uri = xmlStrdup(base);
    if (*uri == NULL)
        return(-1);
    return(0);
}

/*
 * The absolute URI of the argument of fn:doc or fn:doc-available,
 * parsed with libxml2 and resolved against the static base URI as
 * fn:resolve-uri does; an absolute argument is kept as it is. On
 * XP3_DOC_URI_ABSOLUTE, *uri is set to it, to be freed.
 *
 * The result of resolving is parsed again, and one without a scheme
 * is XP3_DOC_URI_UNRESOLVED, so that the resolver only ever gets an
 * absolute URI, as xpath3.h promises, whatever libxml2 builds.
 *
 * libxml2 parses URIs, not IRIs, and only ASCII characters pass its
 * parser, here and in xp3SetBaseURI(), and xmlBuildURI() escapes what
 * it decodes, so the URI is ASCII: the resolver never gets bytes that
 * aren't UTF-8. An IRI with other characters is XP3_DOC_URI_INVALID,
 * as fn:resolve-uri rejects it (doc/DESIGN.md 6.3).
 */
static xp3DocUri
absoluteUri(xp3FuncCall *call, const xmlChar *arg, xmlChar **uri) {
    const xmlChar *base;
    xmlURIPtr parsed;
    int absolute;
    int ret;

    *uri = NULL;
    if (xp3FuncBytes(call, strlen((const char *) arg)) < 0)
        return(XP3_DOC_URI_ERROR);
    ret = xp3UriParse(arg, &parsed);
    if (ret < 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(XP3_DOC_URI_ERROR);
    }
    if (ret > 0)
        return(XP3_DOC_URI_INVALID);
    absolute = (parsed->scheme != NULL);
    xmlFreeURI(parsed);

    if (absolute) {
        *uri = xmlStrdup(arg);
        if (*uri == NULL) {
            xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
            return(XP3_DOC_URI_ERROR);
        }
        return(XP3_DOC_URI_ABSOLUTE);
    }

    base = xp3FuncBaseUri(call);
    if (base == NULL)
        return(XP3_DOC_URI_NO_BASE);
    ret = resolveAgainstBase(arg, base, uri);
    if (ret < 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(XP3_DOC_URI_ERROR);
    }
    if (ret > 0)
        return(XP3_DOC_URI_UNRESOLVED);

    ret = xp3UriParse(*uri, &parsed);
    if (ret < 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        xmlFree(*uri);
        *uri = NULL;
        return(XP3_DOC_URI_ERROR);
    }
    absolute = 0;
    if (ret == 0) {
        absolute = (parsed->scheme != NULL);
        xmlFreeURI(parsed);
    }
    if (!absolute) {
        xmlFree(*uri);
        *uri = NULL;
        return(XP3_DOC_URI_UNRESOLVED);
    }

    /* The argument is at most XP3_STRING_MAX bytes long, as every
     * string is, but the base may make the URI longer */
    if (strlen((const char *) *uri) > XP3_STRING_MAX) {
        xp3FuncError(call, XP3_ERR_LIMIT, "the resolved URI of a document "
                     "would be longer than 2 GB");
        xmlFree(*uri);
        *uri = NULL;
        return(XP3_DOC_URI_ERROR);
    }
    return(XP3_DOC_URI_ABSOLUTE);
}

/*
 * The document an argument of fn:doc or fn:doc-available stands for.
 * Sets *status to what became of the argument and *doc to the
 * document, or to NULL if there is none. Returns 0, or -1 after
 * recording an error.
 */
static int
documentOf(xp3FuncCall *call, const xmlChar *arg, xp3DocUri *status,
           xmlDocPtr *doc) {
    xmlChar *uri;
    int ret;

    *doc = NULL;
    *status = absoluteUri(call, arg, &uri);
    if (*status == XP3_DOC_URI_ERROR)
        return(-1);
    if (*status != XP3_DOC_URI_ABSOLUTE)
        return(0);
    ret = documentFor(call, uri, doc);
    xmlFree(uri);
    return(ret);
}

/*
 * The functions
 */

/**
 * fn:doc#1 (F&O 3.1, 14.6.1): the document node the resolver of the
 * dynamic context gives for the absolute URI of the argument, the
 * same one for the same URI in the whole evaluation. The empty
 * sequence gives the empty sequence. Errors: FODC0005 for an argument
 * that libxml2 doesn't parse as a URI reference, which the spec
 * allows; FODC0002 for a relative URI without a static base URI or
 * with one it doesn't resolve to an absolute URI against, and when
 * there is no document: no resolver, or one that returned NULL.
 *
 * @param call   the call
 * @param args   the URI, xs:string?
 * @param count  1
 * @returns the document node or the empty sequence, or NULL on error
 */
xp3Value *
xp3FnDoc(xp3FuncCall *call, xp3Value **args, int count) {
    const xmlChar *arg;
    xp3DocUri status;
    xmlDocPtr doc;
    xp3Value *result;

    (void) count;
    if (xp3ValueCount(args[0]) == 0)
        return(xp3ValueEmpty());
    arg = xp3FuncString(args[0]);
    if (documentOf(call, arg, &status, &doc) < 0)
        return(NULL);
    if (status == XP3_DOC_URI_INVALID) {
        xp3FuncError(call, XP3_ERR_FODC0005, "\"%.40s\" is not a valid "
                     "URI reference", (const char *) arg);
        return(NULL);
    }
    if (status == XP3_DOC_URI_NO_BASE) {
        xp3FuncError(call, XP3_ERR_FODC0002, "there is no static base URI "
                     "to resolve \"%.40s\" against", (const char *) arg);
        return(NULL);
    }
    if (status == XP3_DOC_URI_UNRESOLVED) {
        xp3FuncError(call, XP3_ERR_FODC0002, "\"%.40s\" can't be resolved "
                     "against the static base URI", (const char *) arg);
        return(NULL);
    }
    if (doc == NULL) {
        xp3FuncError(call, XP3_ERR_FODC0002, "there is no document "
                     "\"%.40s\"", (const char *) arg);
        return(NULL);
    }
    result = xp3ValueSingle(xp3ItemFromNode((xmlNodePtr) doc));
    if (result == NULL)
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
    return(result);
}

/**
 * fn:doc-available#1 (F&O 3.1, 14.6.2): whether fn:doc would return a
 * document node for the argument. It asks the resolver as fn:doc does,
 * through the same table, so fn:doc then returns that document. The
 * empty sequence, a relative URI without a static base URI, a URI
 * without a document and an argument that isn't a URI reference give
 * false. F&O 1.0 and 3.0 raised FODC0005 for the last; the 3.1
 * behaviour applies at every level (doc/DESIGN.md 5.1 and 6.3).
 *
 * @param call   the call
 * @param args   the URI, xs:string?
 * @param count  1
 * @returns an xs:boolean, or NULL on error
 */
xp3Value *
xp3FnDocAvailable(xp3FuncCall *call, xp3Value **args, int count) {
    const xmlChar *arg;
    xp3DocUri status;
    xmlDocPtr doc;

    (void) count;
    if (xp3ValueCount(args[0]) == 0)
        return(xp3FuncAtomic(call, xp3AtomicNewBoolean(0)));
    arg = xp3FuncString(args[0]);
    if (documentOf(call, arg, &status, &doc) < 0)
        return(NULL);
    return(xp3FuncAtomic(call, xp3AtomicNewBoolean(doc != NULL)));
}

/**
 * fn:collection#0 and #1 (F&O 3.1, 14.6.3), and fn:uri-collection#0
 * and #1 (14.6.4): there are no collections, and no default
 * collection, so every call raises FODC0002; the empty sequence asks
 * for the default collection. F&O 1.0 named FODC0004 for a URI that
 * no collection is mapped to; the 3.1 behaviour applies at every level
 * (doc/DESIGN.md 5.1 and 6.3). The argument is not checked: XML Schema
 * 1.1 lets any string be an xs:anyURI, so the FODC0004 that F&O 3.1
 * names for an invalid one never applies.
 *
 * @param call   the call
 * @param args   none, or the URI, xs:string?
 * @param count  0 or 1
 * @returns NULL, after recording the error
 */
xp3Value *
xp3FnCollection(xp3FuncCall *call, xp3Value **args, int count) {
    const xmlChar *uri;

    if ((count == 0) || (xp3ValueCount(args[0]) == 0)) {
        xp3FuncError(call, XP3_ERR_FODC0002, "there is no default "
                     "collection: collections are not available");
        return(NULL);
    }
    uri = xp3FuncString(args[0]);
    xp3FuncError(call, XP3_ERR_FODC0002, "there is no collection "
                 "\"%.40s\": collections are not available",
                 (const char *) uri);
    return(NULL);
}
