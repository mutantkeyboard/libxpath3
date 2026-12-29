/*
 * xp3fndoc.c: fn:doc, fn:doc-available, fn:collection and
 * fn:uri-collection, and the text resources of fn:json-doc
 *
 * Implementations of the functions of F&O 3.1, 14.6.1 to 14.6.4,
 * https://www.w3.org/TR/2017/REC-xpath-functions-31-20170321/, bound
 * to their signatures in xp3func.c, and the reading of text resources
 * that fn:json-doc (17.5.2, in xp3fnjson.c) shares with
 * fn:unparsed-text (14.6.5).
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
 * Text resources come from a resolver of their own
 * (xp3SetTextResolver()), through a table per evaluation that works as
 * the one of documents does and keeps the decoded texts.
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

#include "private/xp3chars.h"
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

/*
 * Text resources
 *
 * fn:json-doc reads its resource as fn:unparsed-text does (F&O 3.1,
 * 17.5.2 and 14.6.5), from the "available text resources" of the
 * dynamic context (XPath 3.1, 2.1.2), which the text resolver gives;
 * they have no relation to the documents of fn:doc (14.6.5, Notes).
 * The table keeps, for each absolute URI the evaluation asked for, the
 * text decoded or the reason there is none, so the resolver is called
 * once per URI and the same URI gives the same text, as determinism
 * requires (1.7.4).
 */

/* What became of a URI the text resolver was asked for */
typedef enum {
    XP3_TEXT_FOUND = 0,
    XP3_TEXT_MISSING,           /* the resolver had none, or refused */
    XP3_TEXT_UNDECODABLE        /* its bytes don't decode */
} xp3TextStatus;

typedef struct {
    xp3TextStatus status;
    xmlChar *text;              /* if found: UTF-8, any code point,
                                 * U+0000 included, followed by a NUL
                                 * byte; NULL for the empty text */
    size_t len;                 /* in bytes, without the last NUL */
} xp3TextEntry;

struct _xp3TextCache {
    xp3TextResolver resolver;
    void *userData;
    xmlHashTablePtr texts;      /* absolute URI -> its xp3TextEntry */
};

/* The encodings fn:json-doc reads (F&O 3.1, 17.5.2; RFC 7159, 8.1) */
typedef enum {
    XP3_ENCODING_UTF8 = 0,
    XP3_ENCODING_UTF16LE,
    XP3_ENCODING_UTF16BE,
    XP3_ENCODING_UTF32LE,
    XP3_ENCODING_UTF32BE
} xp3TextEncoding;

static void
freeTextEntry(void *payload, const xmlChar *name) {
    xp3TextEntry *entry = payload;

    (void) name;
    xmlFree(entry->text);
    xmlFree(entry);
}

/**
 * Create the table of text resources of an evaluation.
 *
 * @param resolver  the text resolver of the dynamic context
 * @param userData  passed to the resolver
 * @returns the table, or NULL if memory allocation failed
 */
xp3TextCache *
xp3TextCacheNew(xp3TextResolver resolver, void *userData) {
    xp3TextCache *cache = xmlMalloc(sizeof(*cache));

    if (cache == NULL)
        return(NULL);
    memset(cache, 0, sizeof(*cache));
    cache->resolver = resolver;
    cache->userData = userData;
    cache->texts = xp3HashCreate();
    if (cache->texts == NULL) {
        xmlFree(cache);
        return(NULL);
    }
    return(cache);
}

/**
 * Free the table of text resources of an evaluation, with the texts.
 *
 * @param cache  the table, may be NULL
 */
void
xp3TextCacheFree(xp3TextCache *cache) {
    if (cache == NULL)
        return;
    xmlHashFree(cache->texts, freeTextEntry);
    xmlFree(cache);
}

/*
 * The encoding of a resource, from its byte order mark, whose length
 * goes into *bomLen, or else from its first bytes. A JSON text starts
 * with a character below U+0080, so its first code unit tells UTF-16
 * and UTF-32 apart, as RFC 4627, 3 did with two: 00 00 00 xx is
 * UTF-32BE, xx 00 00 00 UTF-32LE, 00 xx UTF-16BE, xx 00 UTF-16LE, and
 * anything else UTF-8. FF FE 00 00 is taken as the mark of UTF-32LE,
 * not that of UTF-16LE before U+0000.
 */
static xp3TextEncoding
textEncoding(const unsigned char *data, size_t size, size_t *bomLen) {
    *bomLen = 0;
    if ((size >= 4) && (data[0] == 0x00) && (data[1] == 0x00) &&
        (data[2] == 0xFE) && (data[3] == 0xFF)) {
        *bomLen = 4;
        return(XP3_ENCODING_UTF32BE);
    }
    if ((size >= 4) && (data[0] == 0xFF) && (data[1] == 0xFE) &&
        (data[2] == 0x00) && (data[3] == 0x00)) {
        *bomLen = 4;
        return(XP3_ENCODING_UTF32LE);
    }
    if ((size >= 3) && (data[0] == 0xEF) && (data[1] == 0xBB) &&
        (data[2] == 0xBF)) {
        *bomLen = 3;
        return(XP3_ENCODING_UTF8);
    }
    if ((size >= 2) && (data[0] == 0xFE) && (data[1] == 0xFF)) {
        *bomLen = 2;
        return(XP3_ENCODING_UTF16BE);
    }
    if ((size >= 2) && (data[0] == 0xFF) && (data[1] == 0xFE)) {
        *bomLen = 2;
        return(XP3_ENCODING_UTF16LE);
    }
    if ((size >= 4) && (data[0] == 0) && (data[1] == 0) && (data[2] == 0))
        return(XP3_ENCODING_UTF32BE);
    if ((size >= 4) && (data[1] == 0) && (data[2] == 0) && (data[3] == 0))
        return(XP3_ENCODING_UTF32LE);
    if ((size >= 2) && (data[0] == 0))
        return(XP3_ENCODING_UTF16BE);
    if ((size >= 2) && (data[1] == 0))
        return(XP3_ENCODING_UTF16LE);
    return(XP3_ENCODING_UTF8);
}

/* A 16-bit code unit at data, in the byte order of encoding */
static unsigned int
unit16(xp3TextEncoding encoding, const unsigned char *data) {
    if (encoding == XP3_ENCODING_UTF16BE)
        return(((unsigned int) data[0] << 8) | data[1]);
    return(((unsigned int) data[1] << 8) | data[0]);
}

/* A 32-bit code unit at data, in the byte order of encoding */
static unsigned long
unit32(xp3TextEncoding encoding, const unsigned char *data) {
    if (encoding == XP3_ENCODING_UTF32BE)
        return(((unsigned long) data[0] << 24) |
               ((unsigned long) data[1] << 16) |
               ((unsigned long) data[2] << 8) | data[3]);
    return(((unsigned long) data[3] << 24) |
           ((unsigned long) data[2] << 16) |
           ((unsigned long) data[1] << 8) | data[0]);
}

/*
 * Decode the character at *pos and move past it. Every code point that
 * is a Unicode scalar value decodes, whether XML allows it or not;
 * what doesn't is a byte sequence the encoding doesn't define: UTF-8
 * as RFC 3629 defines it (xp3GetUTF8Char()), a surrogate that isn't
 * part of a pair in UTF-16, a surrogate or a value above U+10FFFF in
 * UTF-32, and a code unit cut off at the end. Returns the code point,
 * or -1 for bytes that don't decode.
 */
static int
decodeChar(xp3TextEncoding encoding, const unsigned char *data,
           size_t size, size_t *pos) {
    size_t left = size - *pos;
    unsigned int high;
    unsigned int low;
    unsigned long value;
    int len;
    int c;

    switch (encoding) {
        case XP3_ENCODING_UTF8:
            len = (left > 4) ? 4 : (int) left;
            c = xp3GetUTF8Char(data + *pos, &len);
            if (c >= 0)
                *pos += (size_t) len;
            return(c);
        case XP3_ENCODING_UTF16LE:
        case XP3_ENCODING_UTF16BE:
            if (left < 2)
                return(-1);
            high = unit16(encoding, data + *pos);
            if ((high >= 0xDC00) && (high <= 0xDFFF))
                return(-1);
            if ((high < 0xD800) || (high > 0xDBFF)) {
                *pos += 2;
                return((int) high);
            }
            if (left < 4)
                return(-1);
            low = unit16(encoding, data + *pos + 2);
            if ((low < 0xDC00) || (low > 0xDFFF))
                return(-1);
            *pos += 4;
            return((int) (0x10000 + ((high - 0xD800) << 10) +
                          (low - 0xDC00)));
        default:
            if (left < 4)
                return(-1);
            value = unit32(encoding, data + *pos);
            if ((value > 0x10FFFF) ||
                ((value >= 0xD800) && (value <= 0xDFFF)))
                return(-1);
            *pos += 4;
            return((int) value);
    }
}

/* The number of bytes of a code point in UTF-8 */
static size_t
utf8Length(int c) {
    if (c < 0x80)
        return(1);
    if (c < 0x800)
        return(2);
    if (c < 0x10000)
        return(3);
    return(4);
}

/*
 * Decode the bytes of a text resource into UTF-8 (F&O 3.1, 17.5.2):
 * UTF-8, UTF-16 or UTF-32, told apart by textEncoding(), without the
 * byte order mark. A first pass checks the bytes and measures the
 * text, so that nothing is allocated for bytes that don't decode or a
 * text longer than a string may be, and the second writes it. On
 * success, *text is set to the text, followed by a NUL byte, or to
 * NULL for the empty text, and *len to its length. Returns XP3_ERR_OK,
 * XP3_ERR_FOUT1190 for bytes that don't decode, XP3_ERR_LIMIT for a
 * text longer than XP3_STRING_MAX bytes, or XP3_ERR_NO_MEMORY.
 */
static xp3ErrCode
decodeText(const unsigned char *data, size_t size, xmlChar **text,
           size_t *len) {
    xp3TextEncoding encoding;
    size_t bomLen;
    size_t total = 0;
    size_t pos;
    size_t out = 0;
    xmlChar *buf;

    *text = NULL;
    *len = 0;
    encoding = textEncoding(data, size, &bomLen);
    for (pos = bomLen; pos < size; ) {
        int c = decodeChar(encoding, data, size, &pos);

        if (c < 0)
            return(XP3_ERR_FOUT1190);
        total += utf8Length(c);
        if (total > XP3_STRING_MAX)
            return(XP3_ERR_LIMIT);
    }
    if (total == 0)
        return(XP3_ERR_OK);

    buf = xmlMalloc(total + 1);
    if (buf == NULL)
        return(XP3_ERR_NO_MEMORY);
    for (pos = bomLen; pos < size; ) {
        int c = decodeChar(encoding, data, size, &pos);

        out += (size_t) xp3EncodeChar(c, buf + out);
    }
    buf[out] = 0;
    *text = buf;
    *len = out;
    return(XP3_ERR_OK);
}

/*
 * Decode what the resolver gave into an entry: the text, or the status
 * of a resource without one. Frees data. Returns 0, or -1 after
 * recording LIMIT or NO_MEMORY.
 */
static int
decodeAnswer(xp3FuncCall *call, const xmlChar *uri, int ret,
             unsigned char *data, size_t size, xp3TextEntry *entry) {
    xp3ErrCode err;

    entry->status = XP3_TEXT_MISSING;
    if ((ret != 0) || ((data == NULL) && (size > 0)))
        return(0);
    if (xp3FuncBytes(call, size) < 0) {
        xmlFree(data);
        return(-1);
    }
    err = decodeText(data, size, &entry->text, &entry->len);
    xmlFree(data);
    if (err == XP3_ERR_OK) {
        entry->status = XP3_TEXT_FOUND;
        return(0);
    }
    if (err == XP3_ERR_FOUT1190) {
        entry->status = XP3_TEXT_UNDECODABLE;
        return(0);
    }
    if (err == XP3_ERR_LIMIT)
        xp3FuncError(call, XP3_ERR_LIMIT, "the text resource \"%.40s\" "
                     "is longer than 2 GB as UTF-8", (const char *) uri);
    else
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
    return(-1);
}

/*
 * Ask the text resolver for an absolute URI and keep the answer in a
 * new entry of the table. Returns 0, or -1 after recording LIMIT or
 * NO_MEMORY.
 */
static int
askResolver(xp3FuncCall *call, xp3TextCache *cache, const xmlChar *uri,
            const xp3TextEntry **found) {
    xp3TextEntry *entry;
    unsigned char *data = NULL;
    size_t size = 0;
    int ret;

    if (xmlHashSize(cache->texts) >= XP3_MAX_TEXT_URIS) {
        xp3FuncError(call, XP3_ERR_LIMIT, "the evaluation would ask for "
                     "more than %d text resource URIs", XP3_MAX_TEXT_URIS);
        return(-1);
    }
    if (xp3FuncSteps(call, XP3_TEXT_RESOLVER_STEPS) < 0)
        return(-1);
    ret = cache->resolver(uri, cache->userData, &data, &size);
    /* After a refusal, the buffer is not the library's (xpath3.h) */
    if (ret != 0)
        data = NULL;

    entry = xmlMalloc(sizeof(*entry));
    if (entry == NULL) {
        xmlFree(data);
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    memset(entry, 0, sizeof(*entry));
    if (decodeAnswer(call, uri, ret, data, size, entry) < 0) {
        freeTextEntry(entry, NULL);
        return(-1);
    }
    if (xmlHashAddEntry(cache->texts, uri, entry) < 0) {
        freeTextEntry(entry, NULL);
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    *found = entry;
    return(0);
}

/*
 * The entry of the table for an absolute URI: the one it keeps, or a
 * new one with the resolver's answer. Sets *entry to NULL if there is
 * no text resolver. Returns 0, or -1 after recording an error.
 */
static int
textFor(xp3FuncCall *call, const xmlChar *uri, const xp3TextEntry **entry) {
    xp3TextCache *cache;

    *entry = NULL;
    if (xp3FuncTextCache(call, &cache) < 0)
        return(-1);
    if (cache == NULL)
        return(0);
    *entry = xmlHashLookup(cache->texts, uri);
    if (*entry != NULL)
        return(0);
    return(askResolver(call, cache, uri, entry));
}

/* Whether a URI has a fragment identifier. Returns 1 or 0, or -1 if
 * memory ran out. */
static int
hasFragment(const xmlChar *uri) {
    xmlURIPtr parsed;
    int ret;

    ret = xp3UriParse(uri, &parsed);
    if (ret < 0)
        return(-1);
    if (ret > 0)
        return(0);
    ret = (parsed->fragment != NULL);
    xmlFreeURI(parsed);
    return(ret);
}

/**
 * Read a text resource for fn:json-doc (F&O 3.1, 17.5.2) as
 * fn:unparsed-text reads it (14.6.5): the argument is resolved against
 * the static base URI as for fn:doc, and the text resolver of the
 * dynamic context gives the bytes for the absolute URI, which are
 * decoded as UTF-8, UTF-16 or UTF-32 (decodeText()). The text belongs
 * to the table of the evaluation and stays valid until it ends.
 * Errors: FOUT1170 for an argument that isn't a URI reference, a
 * relative one without a static base URI or one it can't be resolved
 * against, a fragment identifier, and a URI without a text resource:
 * no resolver, or one that refused; FOUT1190 for bytes that don't
 * decode.
 *
 * @param call  the call
 * @param arg   the argument, a URI reference
 * @param text  set to the text in UTF-8, which may hold U+0000 and
 *              other characters XML doesn't allow; NULL for the empty
 *              text
 * @param len   set to its length in bytes
 * @returns 0, or -1 after recording an error
 */
int
xp3FuncTextResource(xp3FuncCall *call, const xmlChar *arg,
                    const xmlChar **text, size_t *len) {
    const xp3TextEntry *entry = NULL;
    xp3DocUri status;
    xmlChar *uri;
    int fragment;
    int ret;

    *text = NULL;
    *len = 0;
    status = absoluteUri(call, arg, &uri);
    if (status == XP3_DOC_URI_ERROR)
        return(-1);
    if (status == XP3_DOC_URI_INVALID) {
        xp3FuncError(call, XP3_ERR_FOUT1170, "\"%.40s\" is not a valid "
                     "URI reference", (const char *) arg);
        return(-1);
    }
    if (status == XP3_DOC_URI_NO_BASE) {
        xp3FuncError(call, XP3_ERR_FOUT1170, "there is no static base URI "
                     "to resolve \"%.40s\" against", (const char *) arg);
        return(-1);
    }
    if (status == XP3_DOC_URI_UNRESOLVED) {
        xp3FuncError(call, XP3_ERR_FOUT1170, "\"%.40s\" can't be resolved "
                     "against the static base URI", (const char *) arg);
        return(-1);
    }

    fragment = hasFragment(uri);
    if (fragment < 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        xmlFree(uri);
        return(-1);
    }
    if (fragment) {
        xp3FuncError(call, XP3_ERR_FOUT1170, "the URI \"%.40s\" of a text "
                     "resource has a fragment identifier",
                     (const char *) arg);
        xmlFree(uri);
        return(-1);
    }
    ret = textFor(call, uri, &entry);
    xmlFree(uri);
    if (ret < 0)
        return(-1);

    if ((entry == NULL) || (entry->status == XP3_TEXT_MISSING)) {
        xp3FuncError(call, XP3_ERR_FOUT1170, "there is no text resource "
                     "\"%.40s\"", (const char *) arg);
        return(-1);
    }
    if (entry->status == XP3_TEXT_UNDECODABLE) {
        xp3FuncError(call, XP3_ERR_FOUT1190, "the text resource \"%.40s\" "
                     "is not UTF-8, UTF-16 or UTF-32", (const char *) arg);
        return(-1);
    }
    *text = entry->text;
    *len = entry->len;
    return(0);
}
