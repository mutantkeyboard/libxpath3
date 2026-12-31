/*
 * xp3fndoc.c: fn:doc, fn:doc-available, fn:collection,
 * fn:uri-collection, fn:unparsed-text, fn:unparsed-text-lines and
 * fn:unparsed-text-available, and the text resources of fn:json-doc
 *
 * Implementations of the functions of F&O 3.1, 14.6.1 to 14.6.7,
 * https://www.w3.org/TR/2017/REC-xpath-functions-31-20170321/, bound
 * to their signatures in xp3func.c, and the reading of text resources
 * that fn:json-doc (17.5.2, in xp3fnjson.c) shares with the
 * unparsed-text functions.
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
 * the one of documents does and keeps the bytes and the texts decoded
 * from them (D104).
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
 * fn:unparsed-text, fn:unparsed-text-lines and fn:unparsed-text-available
 * (F&O 3.1, 14.6.5 to 14.6.7), and fn:json-doc, which reads its resource
 * as fn:unparsed-text does (17.5.2), read the "available text resources"
 * of the dynamic context (XPath 3.1, 2.1.2), which the text resolver
 * gives; they have no relation to the documents of fn:doc (14.6.5,
 * Notes).
 *
 * The table keeps, for each absolute URI the evaluation asked for, the
 * bytes the resolver gave, or that it gave none, so the resolver is
 * called once per URI. Beside the bytes it keeps each text decoded from
 * them, made when first asked for: one decoded without an encoding
 * argument, and one per encoding such an argument names (D104). The
 * same URI and encoding so give the same text, or the same error, for
 * the whole evaluation, as 14.6.7 requires, and fn:unparsed-text-
 * available agrees with a later fn:unparsed-text. Whether a text has
 * characters XML doesn't allow is checked by each call of the
 * unparsed-text functions, since fn:json-doc keeps them (17.5.2).
 */

/* How bytes are decoded into characters */
typedef enum {
    XP3_ENCODING_UTF8 = 0,
    XP3_ENCODING_UTF16LE,
    XP3_ENCODING_UTF16BE,
    XP3_ENCODING_UTF32LE,
    XP3_ENCODING_UTF32BE,
    XP3_ENCODING_LATIN1,        /* each byte is the code point */
    XP3_ENCODING_ASCII          /* bytes below 0x80 */
} xp3TextEncoding;

/*
 * The ways the table decodes the bytes of a resource: by detection,
 * without an encoding argument, or as one of the encodings such an
 * argument names. Each gives one text per resource.
 */
typedef enum {
    XP3_DECODE_DETECTED = 0,
    XP3_DECODE_UTF8,
    XP3_DECODE_UTF16,           /* by byte order mark, else big-endian */
    XP3_DECODE_UTF16LE,
    XP3_DECODE_UTF16BE,
    XP3_DECODE_UTF32,           /* by byte order mark, else big-endian */
    XP3_DECODE_UTF32LE,
    XP3_DECODE_UTF32BE,
    XP3_DECODE_LATIN1,
    XP3_DECODE_ASCII,
    XP3_DECODE_COUNT            /* the number of ways, not a way */
} xp3TextDecoding;

/* The names an encoding argument may give, compared without regard to
 * case, as XML 1.0, 4.3.3 asks for encoding names */
static const struct {
    const char *name;
    xp3TextDecoding decoding;
} xp3EncodingNames[] = {
    { "UTF-8", XP3_DECODE_UTF8 },
    { "UTF-16", XP3_DECODE_UTF16 },
    { "UTF-16LE", XP3_DECODE_UTF16LE },
    { "UTF-16BE", XP3_DECODE_UTF16BE },
    { "UTF-32", XP3_DECODE_UTF32 },
    { "UTF-32LE", XP3_DECODE_UTF32LE },
    { "UTF-32BE", XP3_DECODE_UTF32BE },
    { "ISO-8859-1", XP3_DECODE_LATIN1 },
    { "latin1", XP3_DECODE_LATIN1 },
    { "l1", XP3_DECODE_LATIN1 },
    { "US-ASCII", XP3_DECODE_ASCII },
    { "ascii", XP3_DECODE_ASCII }
};

/* A text the table decoded one way */
typedef struct {
    int done;                   /* decoded already */
    int undecodable;            /* the bytes don't decode this way */
    xmlChar *text;              /* UTF-8, any code point, U+0000
                                 * included, followed by a NUL byte;
                                 * NULL for the empty text */
    size_t len;                 /* in bytes, without the last NUL */
} xp3DecodedText;

typedef struct {
    int found;                  /* the resolver gave bytes */
    unsigned char *data;        /* the bytes, NULL for none */
    size_t size;
    xp3DecodedText texts[XP3_DECODE_COUNT];
} xp3TextEntry;

struct _xp3TextCache {
    xp3TextResolver resolver;
    void *userData;
    xmlHashTablePtr texts;      /* absolute URI -> its xp3TextEntry */
};

/* What reading a text resource came to */
typedef enum {
    XP3_TEXT_READ = 0,
    XP3_TEXT_INVALID_URI,       /* not a URI reference */
    XP3_TEXT_NO_BASE,           /* relative, without a static base URI */
    XP3_TEXT_UNRESOLVED,        /* not resolved to an absolute URI */
    XP3_TEXT_FRAGMENT,          /* with a fragment identifier */
    XP3_TEXT_MISSING,           /* no resolver, or it had none */
    XP3_TEXT_BAD_ENCODING,      /* not an encoding name (XML 1.0,
                                 * 4.3.3, EncName) */
    XP3_TEXT_UNKNOWN_ENCODING,  /* an encoding the library doesn't
                                 * decode */
    XP3_TEXT_UNDECODABLE,       /* bytes that don't decode */
    XP3_TEXT_NOT_XML            /* a character XML doesn't allow */
} xp3TextOutcome;

static void
freeTextEntry(void *payload, const xmlChar *name) {
    xp3TextEntry *entry = payload;
    int i;

    (void) name;
    for (i = 0; i < XP3_DECODE_COUNT; i++)
        xmlFree(entry->texts[i].text);
    xmlFree(entry->data);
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
 * Free the table of text resources of an evaluation, with the bytes
 * and the texts.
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
 * Decoders
 */

/* Whether data starts with the n bytes of mark */
static int
startsWith(const unsigned char *data, size_t size, const char *mark,
           size_t n) {
    return((size >= n) && (memcmp(data, mark, n) == 0));
}

/*
 * The encoding of a resource without an encoding argument, from its
 * byte order mark, whose length goes into *bomLen, or else from its
 * first bytes: the heuristics F&O 3.1, 14.6.5 allows, and the detection
 * 17.5.2 requires of fn:json-doc. A JSON text starts with a character
 * below U+0080, so its first code unit tells UTF-16 and UTF-32 apart,
 * as RFC 4627, 3 did with two: 00 00 00 xx is UTF-32BE, xx 00 00 00
 * UTF-32LE, 00 xx UTF-16BE, xx 00 UTF-16LE, and anything else UTF-8.
 * FF FE 00 00 is taken as the mark of UTF-32LE, not that of UTF-16LE
 * before U+0000.
 */
static xp3TextEncoding
detectEncoding(const unsigned char *data, size_t size, size_t *bomLen) {
    *bomLen = 0;
    if (startsWith(data, size, "\x00\x00\xFE\xFF", 4)) {
        *bomLen = 4;
        return(XP3_ENCODING_UTF32BE);
    }
    if (startsWith(data, size, "\xFF\xFE\x00\x00", 4)) {
        *bomLen = 4;
        return(XP3_ENCODING_UTF32LE);
    }
    if (startsWith(data, size, "\xEF\xBB\xBF", 3)) {
        *bomLen = 3;
        return(XP3_ENCODING_UTF8);
    }
    if (startsWith(data, size, "\xFE\xFF", 2)) {
        *bomLen = 2;
        return(XP3_ENCODING_UTF16BE);
    }
    if (startsWith(data, size, "\xFF\xFE", 2)) {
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

/* The length of mark if data starts with it, else 0 */
static size_t
markLength(const unsigned char *data, size_t size, const char *mark,
           size_t n) {
    if (startsWith(data, size, mark, n))
        return(n);
    return(0);
}

/*
 * The decoder of a way of decoding, and the length of the byte order
 * mark it drops. An encoding argument wins over a byte order mark
 * (F&O 3.1, 14.6.5: the argument comes before the heuristics, and XML
 * 1.0, F.1 counts the mark among them): a mark of the named encoding is
 * dropped, any other bytes are decoded as characters. UTF-16 and UTF-32
 * take their byte order from the mark, and are big-endian without one.
 */
static xp3TextEncoding
chooseEncoding(xp3TextDecoding decoding, const unsigned char *data,
               size_t size, size_t *bomLen) {
    *bomLen = 0;
    switch (decoding) {
        case XP3_DECODE_DETECTED:
            return(detectEncoding(data, size, bomLen));
        case XP3_DECODE_UTF8:
            *bomLen = markLength(data, size, "\xEF\xBB\xBF", 3);
            return(XP3_ENCODING_UTF8);
        case XP3_DECODE_UTF16:
            *bomLen = markLength(data, size, "\xFF\xFE", 2);
            if (*bomLen > 0)
                return(XP3_ENCODING_UTF16LE);
            *bomLen = markLength(data, size, "\xFE\xFF", 2);
            return(XP3_ENCODING_UTF16BE);
        case XP3_DECODE_UTF16LE:
            *bomLen = markLength(data, size, "\xFF\xFE", 2);
            return(XP3_ENCODING_UTF16LE);
        case XP3_DECODE_UTF16BE:
            *bomLen = markLength(data, size, "\xFE\xFF", 2);
            return(XP3_ENCODING_UTF16BE);
        case XP3_DECODE_UTF32:
            *bomLen = markLength(data, size, "\xFF\xFE\x00\x00", 4);
            if (*bomLen > 0)
                return(XP3_ENCODING_UTF32LE);
            *bomLen = markLength(data, size, "\x00\x00\xFE\xFF", 4);
            return(XP3_ENCODING_UTF32BE);
        case XP3_DECODE_UTF32LE:
            *bomLen = markLength(data, size, "\xFF\xFE\x00\x00", 4);
            return(XP3_ENCODING_UTF32LE);
        case XP3_DECODE_UTF32BE:
            *bomLen = markLength(data, size, "\x00\x00\xFE\xFF", 4);
            return(XP3_ENCODING_UTF32BE);
        case XP3_DECODE_LATIN1:
            return(XP3_ENCODING_LATIN1);
        default:
            return(XP3_ENCODING_ASCII);
    }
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

/* Decode a UTF-16 character at *pos, as decodeChar() does */
static int
decodeUTF16(xp3TextEncoding encoding, const unsigned char *data,
            size_t size, size_t *pos) {
    size_t left = size - *pos;
    unsigned int high;
    unsigned int low;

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
    return((int) (0x10000 + ((high - 0xD800) << 10) + (low - 0xDC00)));
}

/* Decode a UTF-32 character at *pos, as decodeChar() does */
static int
decodeUTF32(xp3TextEncoding encoding, const unsigned char *data,
            size_t size, size_t *pos) {
    unsigned long value;

    if (size - *pos < 4)
        return(-1);
    value = unit32(encoding, data + *pos);
    if ((value > 0x10FFFF) || ((value >= 0xD800) && (value <= 0xDFFF)))
        return(-1);
    *pos += 4;
    return((int) value);
}

/*
 * Decode the character at *pos and move past it. Every code point that
 * is a Unicode scalar value decodes, whether XML allows it or not;
 * what doesn't is a byte sequence the encoding doesn't define: UTF-8
 * as RFC 3629 defines it (xp3GetUTF8Char()), a surrogate that isn't
 * part of a pair in UTF-16, a surrogate or a value above U+10FFFF in
 * UTF-32, a byte above 0x7F in US-ASCII, and a code unit cut off at the
 * end. Every byte is a character in ISO-8859-1. Returns the code point,
 * or -1 for bytes that don't decode.
 */
static int
decodeChar(xp3TextEncoding encoding, const unsigned char *data,
           size_t size, size_t *pos) {
    size_t left = size - *pos;
    int len;
    int c;

    switch (encoding) {
        case XP3_ENCODING_UTF8:
            len = 4;
            if (left < 4)
                len = (int) left;
            c = xp3GetUTF8Char(data + *pos, &len);
            if (c >= 0)
                *pos += (size_t) len;
            return(c);
        case XP3_ENCODING_UTF16LE:
        case XP3_ENCODING_UTF16BE:
            return(decodeUTF16(encoding, data, size, pos));
        case XP3_ENCODING_UTF32LE:
        case XP3_ENCODING_UTF32BE:
            return(decodeUTF32(encoding, data, size, pos));
        case XP3_ENCODING_LATIN1:
            c = data[*pos];
            *pos += 1;
            return(c);
        default:
            c = data[*pos];
            if (c >= 0x80)
                return(-1);
            *pos += 1;
            return(c);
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
 * Measure the text bytes decode to, from start on, in UTF-8, so that
 * nothing is allocated for bytes that don't decode or a text longer
 * than a string may be. Returns XP3_ERR_OK with the length in *total,
 * XP3_ERR_FOUT1190 for bytes that don't decode, or XP3_ERR_LIMIT for a
 * text longer than XP3_STRING_MAX bytes.
 */
static xp3ErrCode
measureText(xp3TextEncoding encoding, const unsigned char *data,
            size_t size, size_t start, size_t *total) {
    size_t pos;

    *total = 0;
    for (pos = start; pos < size; ) {
        int c = decodeChar(encoding, data, size, &pos);

        if (c < 0)
            return(XP3_ERR_FOUT1190);
        *total += utf8Length(c);
        if (*total > XP3_STRING_MAX)
            return(XP3_ERR_LIMIT);
    }
    return(XP3_ERR_OK);
}

/* Write the text that measureText() measured, total bytes, into buf,
 * followed by a NUL byte */
static void
writeText(xp3TextEncoding encoding, const unsigned char *data, size_t size,
          size_t start, xmlChar *buf, size_t total) {
    size_t pos;
    size_t out = 0;

    for (pos = start; pos < size; ) {
        int c = decodeChar(encoding, data, size, &pos);

        out += (size_t) xp3EncodeChar(c, buf + out);
    }
    buf[total] = 0;
}

/*
 * Decode the bytes of an entry one way, once: the first call keeps the
 * text, or that the bytes don't decode, in the entry, and later calls
 * find it there. Each decoding counts the bytes it makes. arg is the
 * argument the resource was asked for by, for messages. Returns 0, or
 * -1 after recording LIMIT or NO_MEMORY.
 */
static int
decodeEntry(xp3FuncCall *call, const xmlChar *arg, xp3TextEntry *entry,
            xp3TextDecoding decoding) {
    xp3DecodedText *decoded = &entry->texts[decoding];
    xp3TextEncoding encoding;
    size_t start;
    size_t total;
    xp3ErrCode err;

    if (decoded->done)
        return(0);
    encoding = chooseEncoding(decoding, entry->data, entry->size, &start);
    err = measureText(encoding, entry->data, entry->size, start, &total);
    if (err == XP3_ERR_LIMIT) {
        xp3FuncError(call, XP3_ERR_LIMIT, "the text resource \"%.40s\" "
                     "is longer than 2 GB as UTF-8", (const char *) arg);
        return(-1);
    }
    if (err == XP3_ERR_FOUT1190) {
        decoded->undecodable = 1;
        decoded->done = 1;
        return(0);
    }
    if (xp3FuncBytes(call, total) < 0)
        return(-1);
    if (total > 0) {
        decoded->text = xmlMalloc(total + 1);
        if (decoded->text == NULL) {
            xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
            return(-1);
        }
        writeText(encoding, entry->data, entry->size, start, decoded->text,
                  total);
        decoded->len = total;
    }
    decoded->done = 1;
    return(0);
}

/*
 * The table
 */

/*
 * Ask the text resolver for an absolute URI and keep its answer, the
 * bytes or that there are none, in a new entry of the table. Returns 0,
 * or -1 after recording LIMIT or NO_MEMORY.
 */
static int
askResolver(xp3FuncCall *call, xp3TextCache *cache, const xmlChar *uri,
            xp3TextEntry **found) {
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
    entry->data = data;
    entry->size = size;
    entry->found = (ret == 0) && ((data != NULL) || (size == 0));
    if (!entry->found)
        entry->size = 0;
    if (xp3FuncBytes(call, entry->size) < 0) {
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
textFor(xp3FuncCall *call, const xmlChar *uri, xp3TextEntry **entry) {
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

/* Whether a string is an encoding name: EncName of XML 1.0, 4.3.3,
 * [A-Za-z] ([A-Za-z0-9._] | '-')* */
static int
isEncodingName(const xmlChar *name) {
    size_t i;

    if (!(((name[0] >= 'A') && (name[0] <= 'Z')) ||
          ((name[0] >= 'a') && (name[0] <= 'z'))))
        return(0);
    for (i = 1; name[i] != 0; i++) {
        xmlChar c = name[i];
        int letter = ((c >= 'A') && (c <= 'Z')) || ((c >= 'a') && (c <= 'z'));
        int digit = (c >= '0') && (c <= '9');

        if (!letter && !digit && (c != '.') && (c != '_') && (c != '-'))
            return(0);
    }
    return(1);
}

/*
 * The way of decoding an encoding argument names. Sets *outcome to
 * XP3_TEXT_BAD_ENCODING or XP3_TEXT_UNKNOWN_ENCODING if it names none.
 */
static xp3TextDecoding
namedDecoding(const xmlChar *encoding, xp3TextOutcome *outcome) {
    size_t i;

    if (!isEncodingName(encoding)) {
        *outcome = XP3_TEXT_BAD_ENCODING;
        return(XP3_DECODE_DETECTED);
    }
    for (i = 0; i < sizeof(xp3EncodingNames) / sizeof(xp3EncodingNames[0]);
         i++) {
        if (xmlStrcasecmp(encoding, BAD_CAST xp3EncodingNames[i].name) == 0)
            return(xp3EncodingNames[i].decoding);
    }
    *outcome = XP3_TEXT_UNKNOWN_ENCODING;
    return(XP3_DECODE_DETECTED);
}

/*
 * Read a text resource as F&O 3.1, 14.6.5 reads it: the argument is
 * resolved against the static base URI as for fn:doc, the text resolver
 * of the dynamic context gives the bytes of the absolute URI, which are
 * decoded by detection without an encoding argument, else as it names.
 * The checks come in that order: the URI, the resource, the name of the
 * encoding, the bytes. Sets *outcome, and on XP3_TEXT_READ *text to the
 * text, which belongs to the table and stays valid until the evaluation
 * ends. Returns 0, or -1 after recording an error.
 */
static int
readText(xp3FuncCall *call, const xmlChar *arg, const xmlChar *encoding,
         xp3TextOutcome *outcome, const xp3DecodedText **text) {
    xp3TextDecoding decoding = XP3_DECODE_DETECTED;
    xp3TextEntry *entry = NULL;
    xp3DocUri status;
    xmlChar *uri;
    int fragment;
    int ret;

    *text = NULL;
    *outcome = XP3_TEXT_READ;
    status = absoluteUri(call, arg, &uri);
    if (status == XP3_DOC_URI_ERROR)
        return(-1);
    if (status == XP3_DOC_URI_INVALID)
        *outcome = XP3_TEXT_INVALID_URI;
    else if (status == XP3_DOC_URI_NO_BASE)
        *outcome = XP3_TEXT_NO_BASE;
    else if (status == XP3_DOC_URI_UNRESOLVED)
        *outcome = XP3_TEXT_UNRESOLVED;
    if (*outcome != XP3_TEXT_READ)
        return(0);

    fragment = hasFragment(uri);
    ret = 0;
    if (fragment == 0)
        ret = textFor(call, uri, &entry);
    xmlFree(uri);
    if (fragment < 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    if (fragment) {
        *outcome = XP3_TEXT_FRAGMENT;
        return(0);
    }
    if (ret < 0)
        return(-1);
    if ((entry == NULL) || !entry->found) {
        *outcome = XP3_TEXT_MISSING;
        return(0);
    }

    if (encoding != NULL) {
        decoding = namedDecoding(encoding, outcome);
        if (*outcome != XP3_TEXT_READ)
            return(0);
    }
    if (decodeEntry(call, arg, entry, decoding) < 0)
        return(-1);
    if (entry->texts[decoding].undecodable) {
        *outcome = XP3_TEXT_UNDECODABLE;
        return(0);
    }
    *text = &entry->texts[decoding];
    return(0);
}

/*
 * Record the error of a text resource that wasn't read: FOUT1170 for
 * the URI or the resource, FOUT1190 for the encoding, the bytes or the
 * characters. Bytes that don't decode are FOUT1190 also without an
 * encoding argument, for fn:json-doc (D95) and the unparsed-text
 * functions (D104) alike: detection always infers an encoding, UTF-8
 * at the latest, so FOUT1200 never arises.
 */
static void
textError(xp3FuncCall *call, const xmlChar *arg, const xmlChar *encoding,
          xp3TextOutcome outcome) {
    const char *name = (const char *) arg;

    switch (outcome) {
        case XP3_TEXT_INVALID_URI:
            xp3FuncError(call, XP3_ERR_FOUT1170, "\"%.40s\" is not a valid "
                         "URI reference", name);
            break;
        case XP3_TEXT_NO_BASE:
            xp3FuncError(call, XP3_ERR_FOUT1170, "there is no static base "
                         "URI to resolve \"%.40s\" against", name);
            break;
        case XP3_TEXT_UNRESOLVED:
            xp3FuncError(call, XP3_ERR_FOUT1170, "\"%.40s\" can't be "
                         "resolved against the static base URI", name);
            break;
        case XP3_TEXT_FRAGMENT:
            xp3FuncError(call, XP3_ERR_FOUT1170, "the URI \"%.40s\" of a "
                         "text resource has a fragment identifier", name);
            break;
        case XP3_TEXT_MISSING:
            xp3FuncError(call, XP3_ERR_FOUT1170, "there is no text "
                         "resource \"%.40s\"", name);
            break;
        case XP3_TEXT_BAD_ENCODING:
            xp3FuncError(call, XP3_ERR_FOUT1190, "\"%.40s\" is not an "
                         "encoding name", (const char *) encoding);
            break;
        case XP3_TEXT_UNKNOWN_ENCODING:
            xp3FuncError(call, XP3_ERR_FOUT1190, "the encoding \"%.40s\" is "
                         "not supported", (const char *) encoding);
            break;
        case XP3_TEXT_UNDECODABLE:
            if (encoding != NULL)
                xp3FuncError(call, XP3_ERR_FOUT1190, "the text resource "
                             "\"%.40s\" is not %.40s", name,
                             (const char *) encoding);
            else
                xp3FuncError(call, XP3_ERR_FOUT1190, "the text resource "
                             "\"%.40s\" is not UTF-8, UTF-16 or UTF-32",
                             name);
            break;
        default:
            xp3FuncError(call, XP3_ERR_FOUT1190, "the text resource "
                         "\"%.40s\" has a character XML doesn't allow",
                         name);
            break;
    }
}

/**
 * Read a text resource for fn:json-doc (F&O 3.1, 17.5.2) as
 * fn:unparsed-text#1 reads it (14.6.5): the argument is resolved
 * against the static base URI as for fn:doc, and the text resolver of
 * the dynamic context gives the bytes for the absolute URI, which are
 * decoded as UTF-8, UTF-16 or UTF-32, told apart by their byte order
 * mark or first bytes (detectEncoding()). The text belongs to the
 * table of the evaluation and stays valid until it ends. Errors:
 * FOUT1170 for an argument that isn't a URI reference, a relative one
 * without a static base URI or one it can't be resolved against, a
 * fragment identifier, and a URI without a text resource: no resolver,
 * or one that refused; FOUT1190 for bytes that don't decode.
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
    const xp3DecodedText *decoded;
    xp3TextOutcome outcome;

    *text = NULL;
    *len = 0;
    if (readText(call, arg, NULL, &outcome, &decoded) < 0)
        return(-1);
    if (outcome != XP3_TEXT_READ) {
        textError(call, arg, NULL, outcome);
        return(-1);
    }
    *text = decoded->text;
    *len = decoded->len;
    return(0);
}

/*
 * fn:unparsed-text and its companions
 */

/*
 * Whether a decoded text has characters XML 1.0 doesn't allow
 * (production Char, 2.2), which the unparsed-text functions refuse.
 * Decoded texts are UTF-8, so a byte can tell: a byte below 0x20 other
 * than tab, newline and carriage return, or U+FFFE and U+FFFF, EF BF BE
 * and EF BF BF; decoding never makes surrogates.
 */
static int
hasNonXmlChar(const xmlChar *text, size_t len) {
    size_t i;

    for (i = 0; i < len; i++) {
        xmlChar c = text[i];

        if ((c < 0x20) && (c != 0x9) && (c != 0xA) && (c != 0xD))
            return(1);
        if ((c == 0xEF) && (i + 2 < len) && (text[i + 1] == 0xBF) &&
            ((text[i + 2] == 0xBE) || (text[i + 2] == 0xBF)))
            return(1);
    }
    return(0);
}

/*
 * The text of a call of fn:unparsed-text, fn:unparsed-text-lines or
 * fn:unparsed-text-available, whose first argument is not the empty
 * sequence: read by readText(), with the encoding argument if there is
 * one, and checked for characters XML doesn't allow, which counts its
 * bytes. Sets *outcome, and on XP3_TEXT_READ *text and *len. Returns
 * 0, or -1 after recording an error.
 */
static int
unparsedText(xp3FuncCall *call, xp3Value **args, int count,
             xp3TextOutcome *outcome, const xmlChar **text, size_t *len) {
    const xmlChar *encoding = NULL;
    const xp3DecodedText *decoded;

    *text = BAD_CAST "";
    *len = 0;
    if (count > 1)
        encoding = xp3FuncString(args[1]);
    if (readText(call, xp3FuncString(args[0]), encoding, outcome,
                 &decoded) < 0)
        return(-1);
    if (*outcome != XP3_TEXT_READ)
        return(0);
    if (xp3FuncBytes(call, decoded->len) < 0)
        return(-1);
    if (hasNonXmlChar(decoded->text, decoded->len)) {
        *outcome = XP3_TEXT_NOT_XML;
        return(0);
    }
    if (decoded->text != NULL)
        *text = decoded->text;
    *len = decoded->len;
    return(0);
}

/* Record the error of an unparsed-text function that read no text */
static void
unparsedError(xp3FuncCall *call, xp3Value **args, int count,
              xp3TextOutcome outcome) {
    const xmlChar *encoding = NULL;

    if (count > 1)
        encoding = xp3FuncString(args[1]);
    textError(call, xp3FuncString(args[0]), encoding, outcome);
}

/* A new xs:string of len bytes of text, counted as made */
static xp3Value *
newString(xp3FuncCall *call, const xmlChar *text, size_t len) {
    if (xp3FuncBytes(call, len) < 0)
        return(NULL);
    return(xp3FuncAtomic(call, xp3AtomicNewString(XP3_TYPE_STRING, text,
                                                  len)));
}

/**
 * fn:unparsed-text#1 and #2 (F&O 3.1, 14.6.5): the text of the resource
 * the text resolver gives for the absolute URI of the first argument,
 * decoded by the encoding the second names, or else by its byte order
 * mark or first bytes, as UTF-8 if they tell nothing (D104). The empty
 * sequence gives the empty sequence, without looking at the encoding.
 * Errors: FOUT1170 for a URI without a text resource, as for
 * fn:json-doc (xp3FuncTextResource()); FOUT1190 for an encoding that
 * isn't an encoding name or that the library doesn't decode, for bytes
 * that don't decode, with or without an encoding argument, and for
 * characters XML doesn't allow.
 *
 * @param call   the call
 * @param args   the URI (xs:string?) and the encoding (xs:string)
 * @param count  1 or 2
 * @returns an xs:string or the empty sequence, or NULL on error
 */
xp3Value *
xp3FnUnparsedText(xp3FuncCall *call, xp3Value **args, int count) {
    xp3TextOutcome outcome;
    const xmlChar *text;
    size_t len;

    if (xp3ValueCount(args[0]) == 0)
        return(xp3ValueEmpty());
    if (unparsedText(call, args, count, &outcome, &text, &len) < 0)
        return(NULL);
    if (outcome != XP3_TEXT_READ) {
        unparsedError(call, args, count, outcome);
        return(NULL);
    }
    return(newString(call, text, len));
}

/* Add a line of a text to a sequence being built. Returns 0, or -1
 * after recording an error. */
static int
addLine(xp3FuncCall *call, xp3SeqBuilder *builder, const xmlChar *line,
        size_t len) {
    xp3Atomic *atomic;

    if ((xp3FuncSteps(call, 1) < 0) || (xp3FuncBytes(call, len) < 0))
        return(-1);
    atomic = xp3AtomicNewString(XP3_TYPE_STRING, line, len);
    if (atomic == NULL) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    return(xp3FuncBuilderAdd(call, builder, xp3ItemFromAtomic(atomic)));
}

/**
 * fn:unparsed-text-lines#1 and #2 (F&O 3.1, 14.6.6): the lines of the
 * text fn:unparsed-text gives, as
 * tokenize($text, '\r\n|\r|\n')[not(position() = last() and . = '')]
 * gives them: lines end at CR LF, CR or LF, and a line end at the end
 * of the text starts no line. An empty text gives the empty sequence,
 * a single LF one empty line. Each line costs a step. Errors as for
 * fn:unparsed-text.
 *
 * @param call   the call
 * @param args   the URI (xs:string?) and the encoding (xs:string)
 * @param count  1 or 2
 * @returns the xs:string lines, or NULL on error
 */
xp3Value *
xp3FnUnparsedTextLines(xp3FuncCall *call, xp3Value **args, int count) {
    xp3TextOutcome outcome;
    xp3SeqBuilder builder;
    const xmlChar *text;
    size_t start = 0;
    size_t pos = 0;
    size_t len;

    if (xp3ValueCount(args[0]) == 0)
        return(xp3ValueEmpty());
    if (unparsedText(call, args, count, &outcome, &text, &len) < 0)
        return(NULL);
    if (outcome != XP3_TEXT_READ) {
        unparsedError(call, args, count, outcome);
        return(NULL);
    }
    xp3FuncBuilderInit(call, &builder);
    while (pos < len) {
        if ((text[pos] != '\n') && (text[pos] != '\r')) {
            pos++;
            continue;
        }
        if (addLine(call, &builder, text + start, pos - start) < 0)
            goto error;
        if ((text[pos] == '\r') && (pos + 1 < len) && (text[pos + 1] == '\n'))
            pos++;
        pos++;
        start = pos;
    }
    if ((start < len) &&
        (addLine(call, &builder, text + start, len - start) < 0))
        goto error;
    return(xp3FuncBuilderFinish(call, &builder));

error:
    xp3SeqBuilderClear(&builder);
    return(NULL);
}

/**
 * fn:unparsed-text-available#1 and #2 (F&O 3.1, 14.6.7): whether
 * fn:unparsed-text would return a string for the same arguments: false
 * wherever it would raise FOUT1170 or FOUT1190, and for the empty
 * sequence. It reads the resource through the same table, so a later
 * call of fn:unparsed-text with the same arguments agrees. Limits and
 * memory are still errors.
 *
 * @param call   the call
 * @param args   the URI (xs:string?) and the encoding (xs:string)
 * @param count  1 or 2
 * @returns an xs:boolean, or NULL on error
 */
xp3Value *
xp3FnUnparsedTextAvailable(xp3FuncCall *call, xp3Value **args, int count) {
    xp3TextOutcome outcome;
    const xmlChar *text;
    size_t len;

    if (xp3ValueCount(args[0]) == 0)
        return(xp3FuncAtomic(call, xp3AtomicNewBoolean(0)));
    if (unparsedText(call, args, count, &outcome, &text, &len) < 0)
        return(NULL);
    return(xp3FuncAtomic(call, xp3AtomicNewBoolean(
        outcome == XP3_TEXT_READ)));
}
