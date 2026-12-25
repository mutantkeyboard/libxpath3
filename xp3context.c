/*
 * xp3context.c: static context
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <stdint.h>
#include <string.h>

#include <libxml/hash.h>
#include <libxml/tree.h>
#include <libxml/uri.h>
#include <libxml/xmlmemory.h>
#include <libxml/xmlstring.h>

#include "private/xp3chars.h"
#include "private/xp3context.h"
#include "private/xp3error.h"
#include "private/xp3func.h"
#include "private/xp3ops.h"
#include "private/xp3static.h"
#include "private/xp3unicode.h"


/* Namespaces bound in every new static context */
static const struct {
    const char *prefix;
    const char *uri;
} xp3PredeclaredNs[] = {
    { "xml",   XP3_NS_XML },
    { "xs",    XP3_NS_XS },
    { "xsi",   XP3_NS_XSI },
    { "fn",    XP3_NS_FN },
    { "math",  XP3_NS_MATH },
    { "map",   XP3_NS_MAP },
    { "array", XP3_NS_ARRAY },
    { "err",   XP3_ERR_NS }
};

/* The unnamed decimal format until one is declared, with the values
 * F&O 3.1, 4.7.1 calls typical */
static const xp3DecimalFormat xp3DefaultDecimalFormat = {
    NULL, NULL,
    '.', ',', 'e', '-', '%', 0x2030, '0', '#', ';',
    BAD_CAST "Infinity", BAD_CAST "NaN"
};

/*
 * Bind a prefix, replacing an existing binding. The URI is copied.
 *
 * Returns 0 on success, -1 if memory allocation failed. On failure the
 * previous binding is left unchanged.
 */
static int
xp3BindNs(xp3StaticContext *ctx, const xmlChar *prefix, const xmlChar *uri) {
    xmlChar *copy;

    copy = xmlStrdup(uri);
    if (copy == NULL)
        return(-1);
    if (xmlHashUpdateEntry(ctx->namespaces, prefix, copy,
                           xmlHashDefaultDeallocator) < 0) {
        xmlFree(copy);
        return(-1);
    }
    return(0);
}

/* Free the entries of a name in the function registry */
static void
xp3FreeFunctions(void *payload, const xmlChar *name) {
    xp3ExtFunction *func = payload;

    (void) name;
    while (func != NULL) {
        xp3ExtFunction *next = func->next;

        xmlFree(func);
        func = next;
    }
}

/**
 * Create a hash table with a dictionary of its own, for the names of
 * its entries. Before libxml2 2.11, a table without a dictionary
 * copies each name with xmlStrdup() and doesn't check the result: when
 * the allocation fails, xmlHashAddEntry() and xmlHashUpdateEntry()
 * still add the entry, with a NULL name, and return 0, so the failure
 * is lost and xmlHashScan() later passes the NULL name. A table with a
 * dictionary takes its names from xmlDictLookup(), whose failure every
 * version checks. The table holds a reference to the dictionary and
 * frees it with itself.
 *
 * @returns the table, or NULL if memory allocation failed
 */
xmlHashTable *
xp3HashCreate(void) {
    xmlDictPtr dict = xmlDictCreate();
    xmlHashTable *table;

    if (dict == NULL)
        return(NULL);
    table = xmlHashCreateDict(0, dict);
    xmlDictFree(dict);
    return(table);
}

/**
 * Create a static context.
 *
 * The new context accepts XPath 3.1 and has the prefixes xml, xs, xsi,
 * fn, math, map, array and err bound to their standard namespaces.
 *
 * @returns the new context, or NULL if memory allocation failed
 */
xp3StaticContext *
xp3NewStaticContext(void) {
    xp3StaticContext *ctx;
    size_t i;

    ctx = xmlMalloc(sizeof(*ctx));
    if (ctx == NULL)
        return(NULL);
    memset(ctx, 0, sizeof(*ctx));
    ctx->level = XP3_DEFAULT_LANGUAGE_LEVEL;
    ctx->maxExprLength = XP3_DEFAULT_MAX_EXPR_LENGTH;
    ctx->maxParseDepth = XP3_DEFAULT_MAX_PARSE_DEPTH;

    ctx->namespaces = xp3HashCreate();
    if (ctx->namespaces == NULL)
        goto error;

    for (i = 0; i < sizeof(xp3PredeclaredNs) / sizeof(xp3PredeclaredNs[0]);
         i++) {
        if (xp3BindNs(ctx, BAD_CAST xp3PredeclaredNs[i].prefix,
                      BAD_CAST xp3PredeclaredNs[i].uri) < 0)
            goto error;
    }

    return(ctx);

error:
    xp3FreeStaticContext(ctx);
    return(NULL);
}

/**
 * Free a static context. NULL is ignored.
 *
 * @param ctx  the context
 */
void
xp3FreeStaticContext(xp3StaticContext *ctx) {
    int i;

    if (ctx == NULL)
        return;
    for (i = 0; i < ctx->decimalFormatCount; i++)
        xmlFree(ctx->decimalFormats[i]);
    xmlFree(ctx->decimalFormats);
    xmlHashFree(ctx->namespaces, xmlHashDefaultDeallocator);
    xmlHashFree(ctx->variables, NULL);
    xmlHashFree(ctx->functions, xp3FreeFunctions);
    xmlFree(ctx->defaultElementNs);
    xmlFree(ctx->baseUri);
    xmlFree(ctx);
}

/**
 * Set the XPath version that expressions compiled with this context
 * may use.
 *
 * At a lower level, constructs and functions from later versions are
 * rejected when compiling. The semantics of accepted expressions do
 * not change.
 *
 * @param ctx    the context
 * @param level  #XP3_XPATH_20, #XP3_XPATH_30 or #XP3_XPATH_31
 * @returns 0 on success, -1 if ctx is NULL or level is not one of the
 *          values above
 */
int
xp3SetStaticContextLanguageLevel(xp3StaticContext *ctx,
                                 xp3LanguageLevel level) {
    if (ctx == NULL)
        return(-1);

    switch (level) {
        case XP3_XPATH_20:
        case XP3_XPATH_30:
        case XP3_XPATH_31:
            ctx->level = level;
            return(0);
        default:
            return(-1);
    }
}

/**
 * Bind a namespace prefix for expressions compiled with this context.
 *
 * An existing binding of the prefix is replaced. A NULL or empty URI
 * removes the binding. The prefix "xmlns" cannot be bound, and "xml"
 * can only be bound to its standard namespace.
 *
 * @param ctx     the context
 * @param prefix  the prefix, a valid NCName
 * @param uri     the namespace URI, or NULL or "" to remove the binding
 * @returns 0 on success, -1 if an argument is invalid or memory
 *          allocation failed. On failure the previous binding is kept.
 */
int
xp3DeclareNamespace(xp3StaticContext *ctx, const xmlChar *prefix,
                    const xmlChar *uri) {
    if ((ctx == NULL) || (prefix == NULL))
        return(-1);
    if (xmlValidateNCName(prefix, 0) != 0)
        return(-1);
    if (xmlStrEqual(prefix, BAD_CAST "xmlns"))
        return(-1);
    if (xmlStrEqual(prefix, BAD_CAST "xml"))
        return(xmlStrEqual(uri, BAD_CAST XP3_NS_XML) ? 0 : -1);

    if ((uri == NULL) || (*uri == 0)) {
        xmlHashRemoveEntry(ctx->namespaces, prefix, xmlHashDefaultDeallocator);
        return(0);
    }

    return(xp3BindNs(ctx, prefix, uri));
}

/**
 * Set the default element/type namespace: the namespace of unprefixed
 * element and type names in expressions compiled with this context.
 * Attribute, variable and function names are not affected. The default
 * is no namespace.
 *
 * @param ctx  the context
 * @param uri  the namespace URI, or NULL or "" for no namespace
 * @returns 0 on success, -1 if ctx is NULL or memory allocation failed.
 *          On failure the previous namespace is kept.
 */
int
xp3SetDefaultElementNamespace(xp3StaticContext *ctx, const xmlChar *uri) {
    xmlChar *copy = NULL;

    if (ctx == NULL)
        return(-1);
    if ((uri != NULL) && (*uri != 0)) {
        copy = xmlStrdup(uri);
        if (copy == NULL)
            return(-1);
    }
    xmlFree(ctx->defaultElementNs);
    ctx->defaultElementNs = copy;
    return(0);
}

/*
 * Whether a URI is absolute: libxml2's parser (RFC 3986) accepts it as
 * a URI reference and finds a scheme. Returns 1, 0, or -1 if memory ran
 * out.
 */
static int
xp3IsAbsoluteUri(const xmlChar *uri) {
    xmlURIPtr parsed;
    int absolute;
    int ret = xp3UriParse(uri, &parsed);

    if (ret < 0)
        return(-1);
    if (ret > 0)
        return(0);
    absolute = (parsed->scheme != NULL);
    xmlFreeURI(parsed);
    return(absolute);
}

/**
 * Set the static base URI (XPath 3.1, 2.1.1): what fn:static-base-uri()
 * returns, and what fn:resolve-uri#1 resolves relative URIs against.
 * Without one, fn:static-base-uri() is the empty sequence and resolving
 * a relative URI raises FONS0005. A URI is absolute if libxml2's URI
 * parser accepts it and finds a scheme in it. Expressions compiled
 * afterwards keep a copy of it, so the context may change or be freed
 * after compiling.
 *
 * @param ctx  the static context
 * @param uri  an absolute URI in UTF-8, copied, or NULL to unset it
 * @returns 0, or -1 if ctx is NULL, the URI isn't absolute or isn't
 *          UTF-8, or memory ran out. On failure the previous URI is
 *          kept.
 */
int
xp3SetBaseURI(xp3StaticContext *ctx, const xmlChar *uri) {
    xmlChar *copy;

    if (ctx == NULL)
        return(-1);
    if (uri == NULL) {
        xmlFree(ctx->baseUri);
        ctx->baseUri = NULL;
        return(0);
    }
    if (!xmlCheckUTF8(uri))
        return(-1);
    if (xp3IsAbsoluteUri(uri) <= 0)
        return(-1);
    copy = xmlStrdup(uri);
    if (copy == NULL)
        return(-1);
    xmlFree(ctx->baseUri);
    ctx->baseUri = copy;
    return(0);
}

/*
 * Decimal formats
 */

/* The code point of a value that must be one character, or -1 if it
 * isn't one XML character in UTF-8 */
static int
singleChar(const xmlChar *value) {
    size_t len = strlen((const char *) value);
    size_t pos = 0;
    int c;

    if ((len == 0) || !xp3IsValidUTF8(value, len))
        return(-1);
    c = xp3NextChar(value, len, &pos);
    if ((pos != len) || !xp3IsXmlChar(c))
        return(-1);
    return(c);
}

/* Whether a value for the infinity or NaN string is UTF-8 of XML
 * characters, of at most XP3_MAX_DECIMAL_FORMAT_STRING bytes */
static int
isFormatString(const xmlChar *value) {
    size_t len = strlen((const char *) value);
    size_t pos = 0;

    if (len > XP3_MAX_DECIMAL_FORMAT_STRING)
        return(0);
    if (!xp3IsValidUTF8(value, len))
        return(0);
    while (pos < len) {
        if (!xp3IsXmlChar(xp3NextChar(value, len, &pos)))
            return(0);
    }
    return(1);
}

/* Set a property of a format being declared to a value. Returns 0, or
 * -1 if the value doesn't suit the property. */
static int
setProperty(xp3DecimalFormat *format, xp3DecimalFormatProperty property,
            const xmlChar *value) {
    int c;

    if ((property == XP3_DECIMAL_FORMAT_INFINITY) ||
        (property == XP3_DECIMAL_FORMAT_NAN)) {
        if (!isFormatString(value))
            return(-1);
        if (property == XP3_DECIMAL_FORMAT_INFINITY)
            format->infinity = value;
        else
            format->nan = value;
        return(0);
    }
    c = singleChar(value);
    if (c < 0)
        return(-1);
    switch (property) {
        case XP3_DECIMAL_FORMAT_DECIMAL_SEPARATOR:
            format->decimalSeparator = c;
            break;
        case XP3_DECIMAL_FORMAT_GROUPING_SEPARATOR:
            format->groupingSeparator = c;
            break;
        case XP3_DECIMAL_FORMAT_MINUS_SIGN:
            format->minusSign = c;
            break;
        case XP3_DECIMAL_FORMAT_PERCENT:
            format->percent = c;
            break;
        case XP3_DECIMAL_FORMAT_PER_MILLE:
            format->perMille = c;
            break;
        case XP3_DECIMAL_FORMAT_ZERO_DIGIT:
            format->zeroDigit = c;
            break;
        case XP3_DECIMAL_FORMAT_DIGIT:
            format->digit = c;
            break;
        case XP3_DECIMAL_FORMAT_PATTERN_SEPARATOR:
            format->patternSeparator = c;
            break;
        default:
            format->exponentSeparator = c;
            break;
    }
    return(0);
}

/* Apply the settings of a declaration to a format. Returns 0, or -1 if
 * a property is unknown or listed twice, or a value is invalid. */
static int
applySettings(xp3DecimalFormat *format,
              const xp3DecimalFormatSetting *settings, size_t count) {
    int last = (int) XP3_DECIMAL_FORMAT_EXPONENT_SEPARATOR;
    unsigned int seen = 0;
    size_t i;

    for (i = 0; i < count; i++) {
        int index = (int) settings[i].property;
        unsigned int bit;

        if ((index < 0) || (index > last))
            return(-1);
        bit = 1u << index;
        if ((seen & bit) || (settings[i].value == NULL))
            return(-1);
        seen |= bit;
        if (setProperty(format, settings[i].property, settings[i].value) < 0)
            return(-1);
    }
    return(0);
}

/*
 * Whether a format is valid (F&O 3.1, 4.7.1): the zero digit is a
 * decimal digit with the value zero, and the characters a picture uses
 * are all different and none is in the digit family. The exponent
 * separator is among them at every language level, as a format serves
 * them all.
 */
static int
isValidFormat(const xp3DecimalFormat *format) {
    int signs[7];
    int zero;
    int i;
    int j;

    if (xp3UnicodeDigitValue(format->zeroDigit, &zero) != 0)
        return(0);
    signs[0] = format->decimalSeparator;
    signs[1] = format->groupingSeparator;
    signs[2] = format->exponentSeparator;
    signs[3] = format->percent;
    signs[4] = format->perMille;
    signs[5] = format->digit;
    signs[6] = format->patternSeparator;
    for (i = 0; i < 7; i++) {
        if ((signs[i] >= format->zeroDigit) &&
            (signs[i] <= format->zeroDigit + 9))
            return(0);
        for (j = i + 1; j < 7; j++) {
            if (signs[i] == signs[j])
                return(0);
        }
    }
    return(1);
}

/* Copy len bytes and a NUL to *cur and move past them. Returns the
 * copy. */
static const xmlChar *
packBytes(xmlChar **cur, const xmlChar *str, size_t len) {
    xmlChar *copy = *cur;

    memcpy(copy, str, len);
    copy[len] = 0;
    *cur += len + 1;
    return(copy);
}

/* A copy of a format in one allocation with its name and strings, to
 * be freed with xmlFree(), or NULL if memory ran out */
static xp3DecimalFormat *
packFormat(const xp3DecimalFormat *format) {
    size_t uriLen = 0;
    size_t nameLen = 0;
    size_t infinityLen = strlen((const char *) format->infinity);
    size_t nanLen = strlen((const char *) format->nan);
    size_t size = sizeof(xp3DecimalFormat);
    xp3DecimalFormat *copy;
    xmlChar *cur;

    if (format->uri != NULL)
        uriLen = strlen((const char *) format->uri);
    if (format->name != NULL)
        nameLen = strlen((const char *) format->name);
    /* The name is bounded only by memory */
    if ((uriLen > SIZE_MAX / 4) || (nameLen > SIZE_MAX / 4))
        return(NULL);
    size += uriLen + nameLen + infinityLen + nanLen + 4;
    copy = xmlMalloc(size);
    if (copy == NULL)
        return(NULL);
    *copy = *format;
    cur = (xmlChar *) (copy + 1);
    if (format->uri != NULL)
        copy->uri = packBytes(&cur, format->uri, uriLen);
    if (format->name != NULL)
        copy->name = packBytes(&cur, format->name, nameLen);
    copy->infinity = packBytes(&cur, format->infinity, infinityLen);
    copy->nan = packBytes(&cur, format->nan, nanLen);
    return(copy);
}

/* The index of the format a context declared with a name, or -1 */
static int
formatIndex(const xp3StaticContext *ctx, const xmlChar *uri,
            const xmlChar *name) {
    int i;

    for (i = 0; i < ctx->decimalFormatCount; i++) {
        const xp3DecimalFormat *format = ctx->decimalFormats[i];

        if (xmlStrEqual(format->uri, uri) && xmlStrEqual(format->name, name))
            return(i);
    }
    return(-1);
}

/* Add a format to a context, or replace the one at index if it isn't
 * -1. Takes over the format, which is freed on failure. Returns 0 or
 * -1. */
static int
storeFormat(xp3StaticContext *ctx, int index, xp3DecimalFormat *format) {
    xp3DecimalFormat **formats;
    size_t count = (size_t) ctx->decimalFormatCount;

    if (index >= 0) {
        xmlFree(ctx->decimalFormats[index]);
        ctx->decimalFormats[index] = format;
        return(0);
    }
    formats = xmlRealloc(ctx->decimalFormats,
                         (count + 1) * sizeof(xp3DecimalFormat *));
    if (formats == NULL) {
        xmlFree(format);
        return(-1);
    }
    formats[count] = format;
    ctx->decimalFormats = formats;
    ctx->decimalFormatCount++;
    return(0);
}

/**
 * Declare a decimal format for fn:format-number (F&O 3.1, 4.7).
 *
 * XPath has no syntax for this, so the application does it, as an
 * XSLT processor does for xsl:decimal-format. The third argument of
 * fn:format-number names a declared format; a name that was never
 * declared raises FODF1280.
 *
 * Properties that aren't listed keep the defaults of the
 * specification. Declaring the same name again replaces the earlier
 * declaration. The format is checked as a whole: the call fails, and
 * changes nothing, if a value that must be one character isn't, if the
 * zero digit isn't a Unicode digit with the value zero, or if two of
 * the characters used in a picture are the same.
 *
 * A context holds at most 256 decimal formats, the unnamed one
 * included, and the infinity and NaN strings have at most 256 bytes
 * each (doc/DESIGN.md 7.3).
 *
 * Expressions compiled earlier keep the formats they were compiled
 * with.
 *
 * @param ctx       the static context
 * @param uri       the namespace URI of the name, or NULL for none
 * @param name      the local name, or NULL (with a NULL uri) for the
 *                  unnamed default format, which fn:format-number#2
 *                  uses
 * @param settings  the properties to set, copied; may be NULL if count
 *                  is 0
 * @param count     the number of settings
 * @returns 0, or -1 if ctx is NULL, the name isn't an NCName, a
 *          property is listed twice or is unknown, the format is
 *          invalid as described above, a string isn't UTF-8, a bound
 *          above would be passed, or memory ran out
 */
int
xp3DeclareDecimalFormat(xp3StaticContext *ctx, const xmlChar *uri,
                        const xmlChar *name,
                        const xp3DecimalFormatSetting *settings,
                        size_t count) {
    xp3DecimalFormat format = xp3DefaultDecimalFormat;
    xp3DecimalFormat *copy;
    int index;

    if (ctx == NULL)
        return(-1);
    if ((uri != NULL) && (*uri == 0))
        uri = NULL;
    if ((name == NULL) && (uri != NULL))
        return(-1);
    if ((name != NULL) && !xp3IsNCName(name))
        return(-1);
    if ((uri != NULL) &&
        !xp3IsValidUTF8(uri, strlen((const char *) uri)))
        return(-1);
    if ((settings == NULL) && (count > 0))
        return(-1);
    format.uri = uri;
    format.name = name;
    if (applySettings(&format, settings, count) < 0)
        return(-1);
    if (!isValidFormat(&format))
        return(-1);

    index = formatIndex(ctx, uri, name);
    if ((index < 0) && (ctx->decimalFormatCount >= XP3_MAX_DECIMAL_FORMATS))
        return(-1);
    copy = packFormat(&format);
    if (copy == NULL)
        return(-1);
    return(storeFormat(ctx, index, copy));
}

/**
 * Find a decimal format of a compiled expression by its name. The
 * unnamed format is the one declared, or the default if none was.
 *
 * @param formats  the formats the expression keeps, or NULL for none
 * @param uri      the namespace URI of the name, NULL for none
 * @param name     the local name, or NULL for the unnamed format
 * @returns the format, or NULL if no format has a name given
 */
const xp3DecimalFormat *
xp3DecimalFormatFind(const xp3DecimalFormats *formats, const xmlChar *uri,
                     const xmlChar *name) {
    int i;

    if (formats != NULL) {
        for (i = 0; i < formats->count; i++) {
            const xp3DecimalFormat *format = &formats->formats[i];

            if (xmlStrEqual(format->uri, uri) &&
                xmlStrEqual(format->name, name))
                return(format);
        }
    }
    if (name == NULL)
        return(&xp3DefaultDecimalFormat);
    return(NULL);
}

/**
 * Declare a variable that expressions compiled with this context may
 * use. Its value is supplied when evaluating. Declaring a variable
 * again has no effect.
 *
 * @param ctx        the context
 * @param uri        the namespace URI of the name, or NULL or "" for
 *                   no namespace
 * @param localName  the local name, a valid NCName
 * @returns 0 on success, -1 if an argument is invalid or memory
 *          allocation failed
 */
int
xp3DeclareVariable(xp3StaticContext *ctx, const xmlChar *uri,
                   const xmlChar *localName) {
    if ((ctx == NULL) || (localName == NULL) ||
        (xmlValidateNCName(localName, 0) != 0))
        return(-1);
    if ((uri != NULL) && (*uri == 0))
        uri = NULL;
    if (xp3StaticContextHasVariable(ctx, uri, localName))
        return(0);
    if (ctx->variables == NULL) {
        ctx->variables = xp3HashCreate();
        if (ctx->variables == NULL)
            return(-1);
    }
    /* The table copies the names; the value only marks the entry. */
    if (xmlHashAddEntry2(ctx->variables, localName, uri, (void *) 1) < 0)
        return(-1);
    return(0);
}

/**
 * Register an extension function, for expressions compiled with this
 * context afterwards.
 *
 * The signature is written as F&O writes them, for example
 * "u:decimal-or-zero($value as item()*) as xs:decimal", and parsed
 * once, here. Its prefixes and the default element namespace of type
 * names are those of the context so far, and parameter names are only
 * for messages. A parameter without "as" is item()*, and so is the
 * result. The name must be in a namespace, and not in one of the
 * namespaces XQuery 3.1, 4.18 reserves: xml, xs, xsi, fn, math, map,
 * array and http://www.w3.org/2012/xquery. An unprefixed name is in
 * the default function namespace, fn, so it is reserved too. One name
 * may have several arities, each registered once.
 *
 * Without #XP3_FUNCTION_DETERMINISTIC in flags, the function is
 * nondeterministic: it is called on each evaluation, also with
 * constant arguments. Compiled expressions copy what they need, so
 * the context may be freed after compiling.
 *
 * Errors: XPST0003 for a syntax error in the signature, XPST0081 for
 * an undeclared prefix, XPST0051 for an unknown or non-atomic type
 * name, XQST0060 for a name in no namespace, XQST0045 for a reserved
 * namespace, XQST0070 for the xmlns namespace, XQST0034 for a name
 * and arity registered already, XQST0039 for a parameter name used
 * twice, UNSUPPORTED for item types the function conversion rules
 * can't check yet (element and attribute tests with a name or type,
 * schema-element(), schema-attribute(), document-node() with an
 * element test, processing-instruction() with a name, typed function,
 * map and array tests, and xs:error), XPDY0130 for a signature beyond
 * the limits of expressions, and NO_MEMORY. On error nothing is
 * registered.
 *
 * @param ctx        the context
 * @param signature  the signature, a NUL-terminated UTF-8 string
 * @param flags      xp3FunctionFlags, 0 for none
 * @param impl       the implementation
 * @param userData   passed to impl; never freed by the library, so it
 *                   must outlive every expression compiled with ctx,
 *                   and every function item of those expressions,
 *                   which keeps its expression alive after
 *                   xp3FreeExpr()
 * @param error      where to store the error, or NULL. It is set to
 *                   NULL on success, and must be freed with
 *                   xp3ErrorFree() otherwise.
 * @returns 0 on success, -1 on error. A NULL ctx, signature or impl,
 *          or an unknown flag, returns -1 without an error.
 */
int
xp3RegisterFunction(xp3StaticContext *ctx, const xmlChar *signature,
                    int flags, xp3FunctionImpl impl, void *userData,
                    xp3Error **error) {
    xp3ExtFunction *func;
    xp3ExtFunction *first;

    if (error != NULL)
        *error = NULL;
    if ((ctx == NULL) || (signature == NULL) || (impl == NULL) ||
        ((flags & ~XP3_FUNCTION_DETERMINISTIC) != 0))
        return(-1);

    func = xp3CompileSignature(ctx, signature, error);
    if (func == NULL)
        return(-1);
    func->impl = impl;
    func->userData = userData;
    if ((flags & XP3_FUNCTION_DETERMINISTIC) == 0)
        func->info.flags |= XP3_FUNC_NONDETERMINISTIC;

    if (ctx->functions == NULL) {
        ctx->functions = xp3HashCreate();
        if (ctx->functions == NULL)
            goto no_memory;
    }
    /* xp3CompileSignature() checked that the arity is new */
    first = xmlHashLookup2(ctx->functions, BAD_CAST func->info.name,
                           func->uri);
    if (first != NULL) {
        func->next = first->next;
        first->next = func;
        return(0);
    }
    if (xmlHashAddEntry2(ctx->functions, BAD_CAST func->info.name,
                         func->uri, func) < 0)
        goto no_memory;
    return(0);

no_memory:
    xmlFree(func);
    if (error != NULL)
        *error = xp3ErrorNoMemory();
    return(-1);
}

/**
 * Look up the namespace URI bound to a prefix. Without a context, the
 * prefixes bound in every new context are used.
 *
 * @param ctx     the context, or NULL
 * @param prefix  the prefix
 * @returns the namespace URI, or NULL if the prefix is not bound or
 *          prefix is NULL
 */
const xmlChar *
xp3StaticContextLookupNs(const xp3StaticContext *ctx, const xmlChar *prefix) {
    size_t i;

    if (prefix == NULL)
        return(NULL);
    if (ctx != NULL)
        return(xmlHashLookup(ctx->namespaces, prefix));
    for (i = 0; i < sizeof(xp3PredeclaredNs) / sizeof(xp3PredeclaredNs[0]);
         i++) {
        if (xmlStrEqual(prefix, BAD_CAST xp3PredeclaredNs[i].prefix))
            return(BAD_CAST xp3PredeclaredNs[i].uri);
    }
    return(NULL);
}

/* The caller's scanner, which scanBinding() calls for each entry of
 * the hash table */
typedef struct {
    xp3NsScanner scan;
    void *data;
} xp3NsScan;

static void
scanBinding(void *payload, void *data, const xmlChar *name) {
    xp3NsScan *scan = data;

    scan->scan(name, payload, scan->data);
}

/**
 * Call a function for each namespace binding of the context, in no
 * particular order. Without a context, the prefixes bound in every new
 * context are used.
 *
 * @param ctx   the context, or NULL
 * @param scan  called with each prefix and its URI
 * @param data  passed to scan
 */
void
xp3StaticContextScanNs(const xp3StaticContext *ctx, xp3NsScanner scan,
                       void *data) {
    xp3NsScan state;
    size_t i;

    if (ctx != NULL) {
        state.scan = scan;
        state.data = data;
        xmlHashScan(ctx->namespaces, scanBinding, &state);
        return;
    }
    for (i = 0; i < sizeof(xp3PredeclaredNs) / sizeof(xp3PredeclaredNs[0]);
         i++)
        scan(BAD_CAST xp3PredeclaredNs[i].prefix,
             BAD_CAST xp3PredeclaredNs[i].uri, data);
}

/**
 * Whether a variable is declared in the context.
 *
 * @param ctx        the context, or NULL for none
 * @param uri        the namespace URI, or NULL for no namespace
 * @param localName  the local name
 * @returns 1 if it is declared, otherwise 0
 */
int
xp3StaticContextHasVariable(const xp3StaticContext *ctx, const xmlChar *uri,
                            const xmlChar *localName) {
    if ((ctx == NULL) || (ctx->variables == NULL) || (localName == NULL))
        return(0);
    return(xmlHashLookup2(ctx->variables, localName, uri) != NULL);
}

typedef struct {
    xp3FuncScanner scan;
    void *data;
} xp3FuncScan;

/* The entry of a name: its arities, chained by next */
static void
scanFunctionName(void *payload, void *data, const xmlChar *name) {
    const xp3ExtFunction *func;
    xp3FuncScan *scan = data;

    (void) name;
    for (func = payload; func != NULL; func = func->next)
        scan->scan(func, scan->data);
}

/**
 * Call a function for each extension function of the context, every
 * arity of every name, in no particular order.
 *
 * @param ctx   the context, or NULL for none
 * @param scan  called with each function
 * @param data  passed to scan
 */
void
xp3StaticContextScanFunctions(const xp3StaticContext *ctx,
                              xp3FuncScanner scan, void *data) {
    xp3FuncScan state;

    if ((ctx == NULL) || (ctx->functions == NULL))
        return;
    state.scan = scan;
    state.data = data;
    xmlHashScan(ctx->functions, scanFunctionName, &state);
}

/**
 * Get the extension functions registered with a name.
 *
 * @param ctx        the context, or NULL for none
 * @param uri        the namespace URI
 * @param localName  the local name
 * @returns the entry of one arity, with the others chained by next,
 *          or NULL if none is registered
 */
const xp3ExtFunction *
xp3StaticContextFunctions(const xp3StaticContext *ctx, const xmlChar *uri,
                          const xmlChar *localName) {
    if ((ctx == NULL) || (ctx->functions == NULL) || (uri == NULL) ||
        (localName == NULL))
        return(NULL);
    return(xmlHashLookup2(ctx->functions, localName, uri));
}
