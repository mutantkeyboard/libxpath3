/*
 * xp3fnstring.c: the functions on strings and URIs, and the collations
 *
 * Implementations of the string and URI functions of F&O 3.1,
 * https://www.w3.org/TR/2017/REC-xpath-functions-31-20170321/, bound
 * to their signatures in xp3func.c. The evaluator has applied the
 * function conversion rules to the arguments already, so an xs:string?
 * argument is the empty sequence or one string, with xs:untypedAtomic
 * cast and xs:anyURI promoted to xs:string.
 *
 * Strings are UTF-8, so comparing them byte by byte compares their
 * codepoints, which is the Unicode codepoint collation (F&O 3.1,
 * 5.3.2), and a substring found byte by byte in valid UTF-8 starts and
 * ends at character boundaries. The HTML ASCII case-insensitive
 * collation (5.3.4) compares the bytes A to Z as a to z, bytes that
 * UTF-8 never uses inside a character of more than one byte. The URIs
 * of the UCA family (5.3.3) fall back to the codepoint collation, as
 * the spec allows; any other collation raises FOCH0002. Text that
 * libxml2 stored without checking may hold bytes that are not UTF-8:
 * each such byte counts as one character, U+FFFD, and is copied
 * unchanged. Matching and comparing see it as U+FFFD too: an argument
 * that isn't valid UTF-8 is matched as a copy with U+FFFD in place of
 * such bytes, and offsets found in the copy are mapped back, so that
 * results are parts of the argument as it is.
 *
 * Results are built in one buffer that doubles as it grows, and
 * searches take linear time, so no function is quadratic in the length
 * of its arguments. A string is at most 2 GB long, as everywhere. Each
 * function counts a step per XP3_BYTES_PER_STEP bytes it reads and
 * makes (xp3FuncBytes()), so the step limit bounds the work on long
 * strings, and checks a result against the byte limit of a fold before
 * building it (xp3FuncStringFits()).
 *
 * Case mappings and normalization take their data from the Unicode
 * tables of xp3unicode.c.
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <libxml/uri.h>
#include <libxml/xmlerror.h>
#include <libxml/xmlmemory.h>
#include <libxml/xmlstring.h>
#include <libxml/xmlversion.h>

#include "private/xp3chars.h"
#include "private/xp3decimal.h"
#include "private/xp3func.h"
#include "private/xp3types.h"
#include "private/xp3unicode.h"
#include "private/xp3value.h"

/* Searches for strings up to this long keep their table on the stack */
#define XP3_SEARCH_STACK 64

/* The default collation of the static context, which has no setter
 * yet: calls without a collation argument resolve it, and
 * fn:default-collation() returns it, so that a setter changes both */
#define XP3_DEFAULT_COLLATION XP3_COLLATION_URI_CODEPOINT

/*
 * Helpers
 */

/* Whitespace as XML 1.0 defines it (production S) */
static int
isSpace(int c) {
    return((c == 0x20) || (c == 0x9) || (c == 0xA) || (c == 0xD));
}

/* The value of an xs:double argument */
static double
argDouble(const xp3Value *value) {
    return(value->u.single.u.atomic->u.d);
}

/* A new xs:string from bytes, as the result: checked against the byte
 * limit and counted as made */
static xp3Value *
newString(xp3FuncCall *call, const xmlChar *str, size_t len) {
    if ((xp3FuncStringFits(call, len) < 0) || (xp3FuncBytes(call, len) < 0))
        return(NULL);
    return(xp3FuncAtomic(call, xp3AtomicNewString(XP3_TYPE_STRING, str,
                                                  len)));
}

/* The string value of the context item, as fn:string#0 gives it, for
 * the functions whose argument defaults to it */
static xp3Value *
contextString(xp3FuncCall *call) {
    return(xp3FnString(call, NULL, 0));
}

/**
 * Start building a string (xp3StrBuf), as the result of a function.
 *
 * @param buf   the buffer
 * @param name  the function, for messages, such as "fn:concat"
 */
void
xp3StrBufInit(xp3StrBuf *buf, const char *name) {
    buf->data = NULL;
    buf->len = 0;
    buf->cap = 0;
    buf->counted = 0;
    buf->name = name;
}

/**
 * Append bytes to a string being built, counted as made, stopping
 * before the string passes the byte limit or the steps run out.
 *
 * @param call  the call
 * @param buf   the buffer, from xp3StrBufInit()
 * @param str   the bytes
 * @param len   their number
 * @returns 0, or -1 after recording LIMIT or NO_MEMORY; the caller then
 *          frees buf->data
 */
int
xp3StrBufAppend(xp3FuncCall *call, xp3StrBuf *buf, const xmlChar *str,
                size_t len) {
    size_t total;

    if (len > XP3_STRING_MAX - buf->len) {
        xp3FuncError(call, XP3_ERR_LIMIT, "the result of %s would be "
                     "longer than 2 GB", buf->name);
        return(-1);
    }
    total = buf->len + len;
    if (xp3FuncStringFits(call, total) < 0)
        return(-1);
    if (total - buf->counted >= XP3_BYTES_PER_STEP) {
        if (xp3FuncBytes(call, total - buf->counted) < 0)
            return(-1);
        /* xp3FuncBytes() counted only whole steps, so the bytes short
         * of a step stay uncounted for the next append */
        buf->counted = total - (total - buf->counted) % XP3_BYTES_PER_STEP;
    }
    if (buf->len + len >= buf->cap) {
        size_t need = buf->len + len + 1;
        size_t cap = (buf->cap > 0) ? buf->cap : 64;
        xmlChar *data;

        while (cap < need)
            cap = (cap > XP3_STRING_MAX / 2) ? XP3_STRING_MAX + 1 : cap * 2;
        data = xmlRealloc(buf->data, cap);
        if (data == NULL) {
            xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
            return(-1);
        }
        buf->data = data;
        buf->cap = cap;
    }
    if (len > 0)
        memcpy(buf->data + buf->len, str, len);
    buf->len += len;
    return(0);
}

/* Append an atomic value cast to xs:string. Returns 0 or -1. */
static int
bufAppendAtomic(xp3FuncCall *call, xp3StrBuf *buf,
                const xp3Atomic *atomic) {
    xmlChar *str;
    int ret;

    /* Casting a string type to xs:string keeps its value */
    if (xp3TypeRepresentation(atomic->type) == XP3_REP_STRING)
        return(xp3StrBufAppend(call, buf, atomic->u.str,
                               strlen((const char *) atomic->u.str)));
    str = xp3AtomicToString(atomic);
    if (str == NULL) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    ret = xp3StrBufAppend(call, buf, str, strlen((const char *) str));
    xmlFree(str);
    return(ret);
}

/**
 * Make the string built the result, and free the buffer.
 * xp3StrBufAppend() checked and counted it already.
 *
 * @param call  the call
 * @param buf   the buffer, empty afterwards
 * @returns an xs:string, or NULL after recording NO_MEMORY
 */
xp3Value *
xp3StrBufFinish(xp3FuncCall *call, xp3StrBuf *buf) {
    xp3Value *result = xp3FuncAtomic(call, xp3AtomicNewString(
        XP3_TYPE_STRING, (buf->data != NULL) ? buf->data : BAD_CAST "",
        buf->len));

    xmlFree(buf->data);
    buf->data = NULL;
    return(result);
}

/* A byte as a collation compares it */
static int
collationByte(xp3Collation collation, xmlChar c) {
    if ((collation == XP3_COLLATION_HTML_ASCII) && (c >= 'A') && (c <= 'Z'))
        return(c - 'A' + 'a');
    return(c);
}

/* Whether two runs of bytes are equal under a collation */
static int
bytesEqual(xp3Collation collation, const xmlChar *str1,
           const xmlChar *str2, size_t len) {
    size_t i;

    if (collation == XP3_COLLATION_CODEPOINT)
        return(memcmp(str1, str2, len) == 0);
    for (i = 0; i < len; i++) {
        if (collationByte(collation, str1[i]) !=
            collationByte(collation, str2[i]))
            return(0);
    }
    return(1);
}

/* A string as it is matched: the argument if it is valid UTF-8, or a
 * copy with U+FFFD for each byte that isn't (xp3ReplaceInvalidUTF8()) */
typedef struct {
    const xmlChar *str;
    size_t len;
    xmlChar *copy;              /* to free, or NULL */
} xp3Matched;

/*
 * Prepare a string for matching, counting the check and the copy as
 * read and made. Returns 0, or -1 after recording LIMIT or NO_MEMORY;
 * matchedClear() is needed in either case.
 */
static int
matchedInit(xp3FuncCall *call, xp3Matched *matched, const xmlChar *str,
            size_t len) {
    matched->str = str;
    matched->len = len;
    matched->copy = NULL;
    if (xp3FuncBytes(call, len) < 0)
        return(-1);
    if (xp3IsValidUTF8(str, len))
        return(0);
    matched->copy = xp3ReplaceInvalidUTF8(str, len, &matched->len);
    if (matched->copy == NULL) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    matched->str = matched->copy;
    return(xp3FuncBytes(call, matched->len));
}

static void
matchedClear(xp3Matched *matched) {
    xmlFree(matched->copy);
    matched->copy = NULL;
}

/* The byte offset in a string of a character boundary at offset off of
 * its copy from xp3ReplaceInvalidUTF8(), where each byte that isn't
 * UTF-8 takes three */
static size_t
originalOffset(const xmlChar *str, size_t len, size_t off) {
    size_t pos = 0;
    size_t copied = 0;

    while ((pos < len) && (copied < off)) {
        size_t start = pos;

        xp3NextChar(str, len, &pos);
        copied += ((pos - start == 1) && (str[start] >= 0x80)) ?
                  3 : pos - start;
    }
    return(pos);
}

/* One step of the algorithm of Knuth, Morris and Pratt: given the
 * number of needle bytes matched so far, the number matched after the
 * byte c, as the collation compares it */
static uint32_t
kmpAdvance(xp3Collation collation, const xmlChar *needle,
           const uint32_t *border, uint32_t matched, int c) {
    while ((matched > 0) && (c != collationByte(collation, needle[matched])))
        matched = border[matched - 1];
    if (c == collationByte(collation, needle[matched]))
        matched++;
    return(matched);
}

/*
 * Find the first occurrence of needle in haystack under a collation,
 * with the algorithm of Knuth, Morris and Pratt, which takes time
 * linear in both lengths, counted as read whole. Sets *at to its byte
 * offset. Returns 1 if found, 0 if not, or -1 after recording LIMIT or
 * NO_MEMORY.
 */
static int
findString(xp3FuncCall *call, xp3Collation collation,
           const xmlChar *haystack, size_t hayLen, const xmlChar *needle,
           size_t needleLen, size_t *at) {
    /* Lengths are below XP3_STRING_MAX, so 32 bits hold a border */
    uint32_t fixed[XP3_SEARCH_STACK];
    uint32_t *border = fixed;
    size_t i;
    uint32_t matched;
    int found = 0;

    *at = 0;
    if (xp3FuncBytes(call, (uint64_t) hayLen + needleLen) < 0)
        return(-1);
    if (needleLen == 0)
        return(1);
    if (needleLen > hayLen)
        return(0);
    if (needleLen > XP3_SEARCH_STACK) {
        if (needleLen > SIZE_MAX / sizeof(uint32_t))
            border = NULL;
        else
            border = xmlMalloc(needleLen * sizeof(uint32_t));
        if (border == NULL) {
            xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
            return(-1);
        }
    }

    /* border[i]: the length of the longest proper prefix of
     * needle[0..i] that is also a suffix of it */
    border[0] = 0;
    for (i = 1, matched = 0; i < needleLen; i++) {
        int c = collationByte(collation, needle[i]);

        matched = kmpAdvance(collation, needle, border, matched, c);
        border[i] = matched;
    }
    for (i = 0, matched = 0; i < hayLen; i++) {
        int c = collationByte(collation, haystack[i]);

        matched = kmpAdvance(collation, needle, border, matched, c);
        if (matched == needleLen) {
            *at = i + 1 - needleLen;
            found = 1;
            break;
        }
    }
    if (border != fixed)
        xmlFree(border);
    return(found);
}

/*
 * Collations
 */

/*
 * Check the rest of a URI of the UCA family (F&O 3.1, 5.3.3) after its
 * path: nothing, or a query of keyword=value parameters separated by
 * semicolons, where the last of a keyword wins. Without a UCA
 * implementation, the codepoint collation is the fallback, which the
 * spec allows unless the query says fallback=no; keywords and values
 * the spec doesn't define are ignored then. Returns NULL if the URI is
 * accepted, or why not.
 */
static const char *
ucaRejection(const xmlChar *rest) {
    int fallback = 1;

    if (*rest == 0)
        return(NULL);
    if (*rest != '?')
        return("it is not a UCA collation URI");
    rest++;
    while (*rest != 0) {
        const xmlChar *start = rest;
        const xmlChar *equals = NULL;

        while ((*rest != 0) && (*rest != ';')) {
            if ((*rest == '=') && (equals == NULL))
                equals = rest;
            rest++;
        }
        /* Empty parameters, as in "?lang=en;", are skipped */
        if (rest > start) {
            if ((equals == NULL) || (equals == start))
                return("its query is not a list of keyword=value "
                       "parameters");
            if ((equals - start == 8) &&
                (memcmp(start, "fallback", 8) == 0)) {
                if ((rest - equals == 3) &&
                    (memcmp(equals + 1, "no", 2) == 0))
                    fallback = 0;
                else
                    fallback = 1;
            }
        }
        if (*rest == ';')
            rest++;
    }
    if (!fallback)
        return("it asks for the UCA without fallback, which is not "
               "implemented");
    return(NULL);
}

/*
 * The collation an absolute collation URI names. Returns 1 and sets
 * *collation if it is supported, 0 if not, with *rejection set to the
 * reason if there is one more specific than not knowing the URI, or
 * -1 after recording LIMIT.
 */
static int
namedCollation(xp3FuncCall *call, const xmlChar *name,
               xp3Collation *collation, const char **rejection) {
    static const size_t ucaLen = sizeof(XP3_COLLATION_URI_UCA) - 1;

    *rejection = NULL;
    if (xmlStrEqual(name, BAD_CAST XP3_COLLATION_URI_CODEPOINT)) {
        *collation = XP3_COLLATION_CODEPOINT;
        return(1);
    }
    if (xmlStrEqual(name, BAD_CAST XP3_COLLATION_URI_HTML_ASCII)) {
        *collation = XP3_COLLATION_HTML_ASCII;
        return(1);
    }
    if (strncmp((const char *) name, XP3_COLLATION_URI_UCA, ucaLen) == 0) {
        /* Only a UCA query is read whole */
        if (xp3FuncBytes(call, strlen((const char *) name)) < 0)
            return(-1);
        *rejection = ucaRejection(name + ucaLen);
        if (*rejection == NULL) {
            *collation = XP3_COLLATION_CODEPOINT;
            return(1);
        }
    }
    return(0);
}

/*
 * A relative collation URI resolved against the static base URI, as
 * fn:resolve-uri#1 resolves it. Sets *relative to whether the URI is a
 * relative reference, and *resolved to it resolved, to be freed, or to
 * NULL if the URI is absolute, isn't a URI reference, or there is no
 * static base URI to resolve it against. Returns 0, or -1 after
 * recording NO_MEMORY.
 */
static int
resolveCollationUri(xp3FuncCall *call, const xmlChar *name,
                    xmlChar **resolved, int *relative) {
    const xmlChar *base = xp3FuncBaseUri(call);
    xmlURIPtr parsed;
    int ret;

    *resolved = NULL;
    *relative = 0;
    ret = xp3UriParse(name, &parsed);
    if (ret < 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    if (ret > 0)
        return(0);
    *relative = (parsed->scheme == NULL);
    xmlFreeURI(parsed);
    if ((!*relative) || (base == NULL))
        return(0);
    ret = xp3UriBuild(name, base, resolved);
    if (ret < 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    return(0);
}

/* Record FOCH0002 for a collation URI, with the reason if there is
 * one more specific than not knowing the URI */
static void
collationError(xp3FuncCall *call, const xmlChar *uri,
               const char *rejection) {
    if (rejection == NULL)
        xp3FuncError(call, XP3_ERR_FOCH0002, "the collation \"%.100s\" is "
                     "not supported", (const char *) uri);
    else
        xp3FuncError(call, XP3_ERR_FOCH0002, "the collation \"%.100s\" is "
                     "not supported: %s", (const char *) uri, rejection);
}

/**
 * Resolve the collation of a call (F&O 3.1, 5.3.5): the collation
 * argument, or the default collation (XP3_DEFAULT_COLLATION) if there
 * is none. A relative URI is resolved against the static base URI;
 * without one it raises FOCH0002, as any URI that isn't supported
 * does.
 *
 * @param call       the call
 * @param uri        the collation argument, an xs:string; NULL for the
 *                   default collation
 * @param collation  set to the collation
 * @returns 0, or -1 after recording FOCH0002, LIMIT or NO_MEMORY
 */
int
xp3FuncCollation(xp3FuncCall *call, const xp3Value *uri,
                 xp3Collation *collation) {
    const char *rejection;
    const xmlChar *name;
    xmlChar *resolved;
    int relative;
    int ret;

    *collation = XP3_COLLATION_CODEPOINT;
    name = (uri != NULL) ? xp3FuncString(uri) : BAD_CAST XP3_DEFAULT_COLLATION;
    ret = namedCollation(call, name, collation, &rejection);
    if (ret != 0)
        return((ret > 0) ? 0 : -1);

    if (resolveCollationUri(call, name, &resolved, &relative) < 0)
        return(-1);
    if (resolved != NULL) {
        ret = namedCollation(call, resolved, collation, &rejection);
        if (ret == 0)
            collationError(call, resolved, rejection);
        xmlFree(resolved);
        return((ret > 0) ? 0 : -1);
    }
    if (relative) {
        xp3FuncError(call, XP3_ERR_FOCH0002, "the collation \"%.100s\" is a "
                     "relative URI, and there is no static base URI to "
                     "resolve it against", (const char *) name);
        return(-1);
    }
    collationError(call, name, rejection);
    return(-1);
}

/**
 * Compare two strings under a collation. The HTML ASCII
 * case-insensitive collation defines only equality; strings are
 * ordered as if A to Z were a to z. A byte that isn't UTF-8 compares
 * as U+FFFD.
 *
 * @param collation  the collation
 * @param str1       the first string
 * @param str2       the second string
 * @returns -1, 0 or 1 as str1 is before, equal to or after str2
 */
int
xp3CollationCompare(xp3Collation collation, const xmlChar *str1,
                    const xmlChar *str2) {
    return(xp3CompareChars(str1, str2,
                           collation == XP3_COLLATION_HTML_ASCII));
}

/* The collation of a function whose last parameter is the optional
 * collation, after arity others */
static int
callCollation(xp3FuncCall *call, xp3Value **args, int count, int arity,
              xp3Collation *collation) {
    return(xp3FuncCollation(call, (count > arity) ? args[arity] : NULL,
                            collation));
}

/**
 * fn:default-collation#0 (F&O 3.1, 15.7): the default collation of the
 * static context, the one calls without a collation argument use.
 *
 * @param call   the call
 * @param args   none
 * @param count  0
 * @returns an xs:string, or NULL on error
 */
xp3Value *
xp3FnDefaultCollation(xp3FuncCall *call, xp3Value **args, int count) {
    (void) args;
    (void) count;
    return(newString(call, BAD_CAST XP3_DEFAULT_COLLATION,
                     sizeof(XP3_DEFAULT_COLLATION) - 1));
}

/*
 * Assembling and disassembling strings
 */

/**
 * fn:codepoints-to-string#1 (F&O 3.1, 5.2.1): the characters with the
 * code points given. Each must be an XML character, or FOCH0001 is
 * raised.
 *
 * @param call   the call
 * @param args   the code points, xs:integer*
 * @param count  1
 * @returns an xs:string, or NULL on error
 */
xp3Value *
xp3FnCodepointsToString(xp3FuncCall *call, xp3Value **args, int count) {
    xp3StrBuf buf;
    xp3Iter iter;
    xp3Item item;
    int found;

    (void) count;
    if (xp3FuncSteps(call, xp3ValueCount(args[0])) < 0)
        return(NULL);
    xp3StrBufInit(&buf, "fn:codepoints-to-string");
    xp3IterInit(&iter, args[0]);
    while ((found = xp3IterNext(&iter, &item)) > 0) {
        xmlChar bytes[4];
        int64_t c = 0;
        int valid;

        valid = (xp3DecimalToInt64(item.u.atomic->u.dec, &c) == 0) &&
                (c >= 0) && (c <= 0x10FFFF) && xp3IsXmlChar((int) c);
        if (!valid) {
            xmlChar *text = xp3AtomicToString(item.u.atomic);

            if (text == NULL)
                xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
            else
                xp3FuncError(call, XP3_ERR_FOCH0001, "%.40s is not the "
                             "code point of an XML character",
                             (const char *) text);
            xmlFree(text);
        }
        xp3ItemUnref(item);
        if ((!valid) ||
            (xp3StrBufAppend(call, &buf, bytes,
                             (size_t) xp3EncodeChar((int) c, bytes)) < 0))
            goto error;
    }
    if (found < 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        goto error;
    }
    return(xp3StrBufFinish(call, &buf));

error:
    xmlFree(buf.data);
    return(NULL);
}

/**
 * fn:string-to-codepoints#1 (F&O 3.1, 5.2.2): the code points of the
 * characters of a string, or the empty sequence for an empty string.
 *
 * @param call   the call
 * @param args   the string, xs:string?
 * @param count  1
 * @returns the xs:integer values, or NULL on error
 */
xp3Value *
xp3FnStringToCodepoints(xp3FuncCall *call, xp3Value **args, int count) {
    const xmlChar *str = xp3FuncString(args[0]);
    size_t len = strlen((const char *) str);
    xp3SeqBuilder builder;
    size_t pos = 0;

    (void) count;
    xp3FuncBuilderInit(call, &builder);
    while (pos < len) {
        xp3Atomic *atomic = xp3AtomicNewInteger(xp3NextChar(str, len, &pos));

        if (atomic == NULL) {
            xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
            goto error;
        }
        if ((xp3FuncBuilderAdd(call, &builder,
                               xp3ItemFromAtomic(atomic)) < 0) ||
            (xp3FuncSteps(call, 1) < 0))
            goto error;
    }
    return(xp3FuncBuilderFinish(call, &builder));

error:
    xp3SeqBuilderClear(&builder);
    return(NULL);
}

/*
 * Comparing strings
 */

/**
 * fn:compare#2 and #3 (F&O 3.1, 5.3.6): -1, 0 or 1 as the first string
 * is before, equal to or after the second under the collation, or the
 * empty sequence if either is empty.
 *
 * @param call   the call
 * @param args   the two strings (xs:string?) and the collation
 *               (xs:string)
 * @param count  2 or 3
 * @returns an xs:integer or the empty sequence, or NULL on error
 */
xp3Value *
xp3FnCompare(xp3FuncCall *call, xp3Value **args, int count) {
    const xmlChar *str1 = xp3FuncString(args[0]);
    const xmlChar *str2 = xp3FuncString(args[1]);
    xp3Collation collation;

    if (callCollation(call, args, count, 2, &collation) < 0)
        return(NULL);
    if ((xp3ValueCount(args[0]) == 0) || (xp3ValueCount(args[1]) == 0))
        return(xp3ValueEmpty());
    if (xp3FuncBytes(call, (uint64_t) strlen((const char *) str1) +
                           strlen((const char *) str2)) < 0)
        return(NULL);
    return(xp3FuncAtomic(call, xp3AtomicNewInteger(xp3CollationCompare(
        collation, str1, str2))));
}

/**
 * fn:codepoint-equal#2 (F&O 3.1, 5.3.7): whether two strings have the
 * same code points, or the empty sequence if either is empty.
 *
 * @param call   the call
 * @param args   the two strings, xs:string?
 * @param count  2
 * @returns an xs:boolean or the empty sequence, or NULL on error
 */
xp3Value *
xp3FnCodepointEqual(xp3FuncCall *call, xp3Value **args, int count) {
    const xmlChar *str1 = xp3FuncString(args[0]);
    const xmlChar *str2 = xp3FuncString(args[1]);

    (void) count;
    if ((xp3ValueCount(args[0]) == 0) || (xp3ValueCount(args[1]) == 0))
        return(xp3ValueEmpty());
    if (xp3FuncBytes(call, (uint64_t) strlen((const char *) str1) +
                           strlen((const char *) str2)) < 0)
        return(NULL);
    return(xp3FuncAtomic(call, xp3AtomicNewBoolean(
        xp3CompareChars(str1, str2, 0) == 0)));
}

/*
 * The key of a string under a collation, as fn:collation-key makes it,
 * written into key if it isn't NULL. Returns its length in bytes.
 */
static size_t
collationKey(xp3Collation collation, const xmlChar *str, size_t len,
             unsigned char *key) {
    unsigned char bytes[4];
    size_t keyLen = 0;
    size_t pos = 0;

    while (pos < len) {
        int c = xp3NextChar(str, len, &pos);
        int n;

        if ((collation == XP3_COLLATION_HTML_ASCII) && (c >= 'A') &&
            (c <= 'Z'))
            c = c - 'A' + 'a';
        n = xp3EncodeChar(c, bytes);
        if (key != NULL)
            memcpy(key + keyLen, bytes, (size_t) n);
        keyLen += (size_t) n;
    }
    return(keyLen);
}

/**
 * fn:collation-key#1 and #2 (F&O 3.1, 5.3.8): a key whose octets
 * compare, as xs:base64Binary values do (11.1.2), as the string does
 * under the collation (D107). It is the UTF-8 of the characters, which
 * orders as code points do, with A to Z as a to z for the HTML ASCII
 * case-insensitive collation, as xp3CollationCompare() folds them, and
 * U+FFFD for each byte that isn't UTF-8, as compare reads it; the UCA
 * collations fall back to the codepoint collation (D20). Every
 * collation makes keys, so FOCH0004 is never raised; FOCH0002 for a
 * collation that isn't supported, as for every collation argument.
 *
 * @param call   the call
 * @param args   the string (xs:string) and the collation (xs:string)
 * @param count  1 or 2
 * @returns an xs:base64Binary, or NULL on error
 */
xp3Value *
xp3FnCollationKey(xp3FuncCall *call, xp3Value **args, int count) {
    const xmlChar *str = xp3FuncString(args[0]);
    size_t len = strlen((const char *) str);
    xp3Collation collation;
    unsigned char *key = NULL;
    size_t keyLen;
    xp3Value *result;

    if (callCollation(call, args, count, 1, &collation) < 0)
        return(NULL);
    if (xp3FuncBytes(call, len) < 0)
        return(NULL);
    /* Only bytes that aren't UTF-8 make the key longer than the
     * string, up to three times */
    keyLen = collationKey(collation, str, len, NULL);
    if (keyLen > XP3_STRING_MAX) {
        xp3FuncError(call, XP3_ERR_LIMIT, "the collation key of a string "
                     "would be longer than 2 GB");
        return(NULL);
    }
    if ((xp3FuncBytes(call, keyLen) < 0) ||
        (xp3FuncStringFits(call, keyLen) < 0))
        return(NULL);
    if (keyLen > 0) {
        key = xmlMalloc(keyLen);
        if (key == NULL) {
            xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
            return(NULL);
        }
        collationKey(collation, str, len, key);
    }
    result = xp3FuncAtomic(call, xp3AtomicNewBinary(XP3_TYPE_BASE64_BINARY,
                                                    key, keyLen));
    xmlFree(key);
    return(result);
}

/* Whether str holds token between whitespace, under a collation */
static int
hasToken(xp3Collation collation, const xmlChar *str, const xmlChar *token,
         size_t tokenLen) {
    while (*str != 0) {
        const xmlChar *start;

        while (isSpace(*str))
            str++;
        start = str;
        while ((*str != 0) && !isSpace(*str))
            str++;
        if (((size_t) (str - start) == tokenLen) &&
            bytesEqual(collation, start, token, tokenLen))
            return(1);
    }
    return(0);
}

/**
 * fn:contains-token#2 and #3 (F&O 3.1, 5.3.9): whether a string of the
 * input, split at whitespace, has the token, stripped of whitespace at
 * both ends. A token with whitespace inside is never found.
 *
 * @param call   the call
 * @param args   the input (xs:string*), the token (xs:string) and the
 *               collation (xs:string)
 * @param count  2 or 3
 * @returns an xs:boolean, or NULL on error
 */
xp3Value *
xp3FnContainsToken(xp3FuncCall *call, xp3Value **args, int count) {
    const xmlChar *token = xp3FuncString(args[1]);
    xp3Collation collation;
    xp3Matched matchedToken;
    size_t tokenLen;
    xp3Iter iter;
    xp3Item item;
    int contained = 0;
    int found = 0;

    if (callCollation(call, args, count, 2, &collation) < 0)
        return(NULL);
    while (isSpace(*token))
        token++;
    tokenLen = strlen((const char *) token);
    while ((tokenLen > 0) && isSpace(token[tokenLen - 1]))
        tokenLen--;
    if (tokenLen == 0)
        return(xp3FuncAtomic(call, xp3AtomicNewBoolean(0)));

    if ((matchedInit(call, &matchedToken, token, tokenLen) < 0) ||
        (xp3FuncSteps(call, xp3ValueCount(args[0])) < 0)) {
        matchedClear(&matchedToken);
        return(NULL);
    }
    xp3IterInit(&iter, args[0]);
    while ((found = xp3IterNext(&iter, &item)) > 0) {
        const xmlChar *str = item.u.atomic->u.str;
        xp3Matched matched;
        int ret = matchedInit(call, &matched, str,
                              strlen((const char *) str));

        if (ret == 0)
            contained = hasToken(collation, matched.str, matchedToken.str,
                                 matchedToken.len);
        matchedClear(&matched);
        xp3ItemUnref(item);
        if (ret < 0) {
            matchedClear(&matchedToken);
            return(NULL);
        }
        if (contained)
            break;
    }
    matchedClear(&matchedToken);
    if ((!contained) && (found < 0)) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(NULL);
    }
    return(xp3FuncAtomic(call, xp3AtomicNewBoolean(contained)));
}

/*
 * Functions on string values
 */

/**
 * fn:concat (F&O 3.1, 5.4.1), with two or more arguments: the
 * arguments cast to xs:string and joined, the empty sequence as the
 * empty string.
 *
 * @param call   the call
 * @param args   the arguments, xs:anyAtomicType?
 * @param count  2 or more
 * @returns an xs:string, or NULL on error
 */
xp3Value *
xp3FnConcat(xp3FuncCall *call, xp3Value **args, int count) {
    xp3StrBuf buf;
    int i;

    xp3StrBufInit(&buf, "fn:concat");
    for (i = 0; i < count; i++) {
        xp3Item item;
        int ret;

        if (xp3ValueCount(args[i]) == 0)
            continue;
        if (xp3ValueItemAt(args[i], 0, &item) <= 0) {
            xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
            goto error;
        }
        ret = bufAppendAtomic(call, &buf, item.u.atomic);
        xp3ItemUnref(item);
        if (ret < 0)
            goto error;
    }
    return(xp3StrBufFinish(call, &buf));

error:
    xmlFree(buf.data);
    return(NULL);
}

/**
 * fn:string-join#1 and #2 (F&O 3.1, 5.4.2): the values cast to
 * xs:string and joined, with the separator between them, or the empty
 * string for the empty sequence.
 *
 * @param call   the call
 * @param args   the values (xs:anyAtomicType*) and the separator
 *               (xs:string)
 * @param count  1 or 2
 * @returns an xs:string, or NULL on error
 */
xp3Value *
xp3FnStringJoin(xp3FuncCall *call, xp3Value **args, int count) {
    const xmlChar *separator = (count == 2) ? xp3FuncString(args[1]) :
                                              BAD_CAST "";
    size_t separatorLen = strlen((const char *) separator);
    xp3StrBuf buf;
    xp3Iter iter;
    xp3Item item;
    int first = 1;
    int found;

    if (xp3FuncSteps(call, xp3ValueCount(args[0])) < 0)
        return(NULL);
    xp3StrBufInit(&buf, "fn:string-join");
    xp3IterInit(&iter, args[0]);
    while ((found = xp3IterNext(&iter, &item)) > 0) {
        int ret = 0;

        if (!first)
            ret = xp3StrBufAppend(call, &buf, separator, separatorLen);
        if (ret == 0)
            ret = bufAppendAtomic(call, &buf, item.u.atomic);
        xp3ItemUnref(item);
        if (ret < 0)
            goto error;
        first = 0;
    }
    if (found < 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        goto error;
    }
    return(xp3StrBufFinish(call, &buf));

error:
    xmlFree(buf.data);
    return(NULL);
}

/* fn:round on an xs:double: the nearest whole number, halves rounded
 * up. Unlike floor(x + 0.5), x - floor(x) is exact, so the largest
 * double below 0.5 rounds to 0. NaN and the infinities stay. */
static double
roundHalfUp(double x) {
    double whole = floor(x);

    if (x - whole >= 0.5)
        whole += 1.0;
    return(whole);
}

/**
 * fn:substring#2 and #3 (F&O 3.1, 5.4.3): the characters at the
 * positions p, counted from 1, with round($start) <= p and, with a
 * length, p < round($start) + round($length), compared as doubles: NaN
 * selects nothing, and so does -INF + INF.
 *
 * @param call   the call
 * @param args   the string (xs:string?), the start and the length
 *               (xs:double)
 * @param count  2 or 3
 * @returns an xs:string, or NULL on error
 */
xp3Value *
xp3FnSubstring(xp3FuncCall *call, xp3Value **args, int count) {
    const xmlChar *str = xp3FuncString(args[0]);
    size_t len = strlen((const char *) str);
    double first = roundHalfUp(argDouble(args[1]));
    double end = 0;
    double position = 1;
    size_t pos = 0;
    size_t from;

    if (xp3FuncBytes(call, len) < 0)
        return(NULL);
    if (count == 3) {
        end = first + roundHalfUp(argDouble(args[2]));
        if (!(first < end))
            return(newString(call, BAD_CAST "", 0));
    } else if (isnan(first)) {
        return(newString(call, BAD_CAST "", 0));
    }
    while ((pos < len) && (position < first)) {
        xp3NextChar(str, len, &pos);
        position += 1;
    }
    from = pos;
    if (count == 3) {
        while ((pos < len) && (position < end)) {
            xp3NextChar(str, len, &pos);
            position += 1;
        }
    } else {
        pos = len;
    }
    return(newString(call, str + from, pos - from));
}

/**
 * fn:string-length#0 and #1 (F&O 3.1, 5.4.4): the number of
 * characters of a string, or of the string value of the context item.
 *
 * @param call   the call
 * @param args   the string, xs:string?
 * @param count  0 or 1
 * @returns an xs:integer, or NULL on error
 */
xp3Value *
xp3FnStringLength(xp3FuncCall *call, xp3Value **args, int count) {
    xp3Value *value = (count == 0) ? contextString(call) :
                                     xp3ValueRef(args[0]);
    const xmlChar *str;
    size_t len;
    size_t pos = 0;
    int64_t chars = 0;

    if (value == NULL)
        return(NULL);
    str = xp3FuncString(value);
    len = strlen((const char *) str);
    if (xp3FuncBytes(call, len) < 0) {
        xp3ValueUnref(value);
        return(NULL);
    }
    while (pos < len) {
        xp3NextChar(str, len, &pos);
        chars++;
    }
    xp3ValueUnref(value);
    return(xp3FuncAtomic(call, xp3AtomicNewInteger(chars)));
}

/**
 * fn:normalize-space#0 and #1 (F&O 3.1, 5.4.5): a string, or the
 * string value of the context item, without whitespace at either end,
 * and with each run of whitespace inside replaced by one space.
 *
 * @param call   the call
 * @param args   the string, xs:string?
 * @param count  0 or 1
 * @returns an xs:string, or NULL on error
 */
xp3Value *
xp3FnNormalizeSpace(xp3FuncCall *call, xp3Value **args, int count) {
    xp3Value *value = (count == 0) ? contextString(call) :
                                     xp3ValueRef(args[0]);
    const xmlChar *in;
    xmlChar *out;
    xp3Value *result;
    size_t inLen;
    size_t len = 0;
    int space = 0;

    if (value == NULL)
        return(NULL);
    in = xp3FuncString(value);
    while (isSpace(*in))
        in++;
    inLen = strlen((const char *) in);
    if (xp3FuncBytes(call, inLen) < 0) {
        xp3ValueUnref(value);
        return(NULL);
    }
    out = xmlMalloc(inLen + 1);
    if (out == NULL) {
        xp3ValueUnref(value);
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(NULL);
    }
    for (; *in != 0; in++) {
        if (isSpace(*in)) {
            space = 1;
            continue;
        }
        if (space)
            out[len++] = ' ';
        space = 0;
        out[len++] = *in;
    }
    result = newString(call, out, len);
    xmlFree(out);
    xp3ValueUnref(value);
    return(result);
}

/*
 * The normalization forms of fn:normalize-unicode, by the effective
 * value of its argument (F&O 3.1, 5.4.6). FULLY-NORMALIZED is not
 * supported, as the spec allows.
 */
static const struct {
    const char *name;
    xp3UnicodeForm form;
} xp3NormalizationForms[] = {
    { "NFC", XP3_UNICODE_NFC },
    { "NFD", XP3_UNICODE_NFD },
    { "NFKC", XP3_UNICODE_NFKC },
    { "NFKD", XP3_UNICODE_NFKD }
};

/* Whether the full upper-case mapping of a string, len bytes, is the
 * ASCII name */
static int
upperCaseIs(const xmlChar *str, size_t len, const char *name) {
    size_t nameLen = strlen(name);
    size_t matched = 0;
    size_t pos = 0;

    while (pos < len) {
        int mapped[XP3_UNICODE_CASE_MAX];
        int count = xp3UnicodeUpper(xp3NextChar(str, len, &pos), mapped);
        int i;

        for (i = 0; i < count; i++) {
            if (matched == nameLen)
                return(0);
            if (mapped[i] != name[matched])
                return(0);
            matched++;
        }
    }
    return(matched == nameLen);
}

/*
 * The normalization form that the argument of fn:normalize-unicode
 * names: its effective value is upper-case(normalize-space($arg)), so
 * whitespace at either end doesn't count, and whitespace inside makes
 * a name that no form has. Sets *form. Returns 1, 0 for the empty
 * effective value, which asks for no normalization, or -1 after
 * recording FOCH0003 or LIMIT.
 */
static int
normalizationForm(xp3FuncCall *call, const xmlChar *arg,
                  xp3UnicodeForm *form) {
    const xmlChar *start = arg;
    size_t len;
    size_t i;

    while (isSpace(*start))
        start++;
    len = strlen((const char *) start);
    if (xp3FuncBytes(call, len) < 0)
        return(-1);
    while ((len > 0) && isSpace(start[len - 1]))
        len--;
    if (len == 0)
        return(0);
    for (i = 0; i < sizeof(xp3NormalizationForms) /
                    sizeof(xp3NormalizationForms[0]); i++) {
        if (upperCaseIs(start, len, xp3NormalizationForms[i].name)) {
            *form = xp3NormalizationForms[i].form;
            return(1);
        }
    }
    xp3FuncError(call, XP3_ERR_FOCH0003, "the normalization form "
                 "\"%.100s\" is not supported", (const char *) arg);
    return(-1);
}

/* fn:normalize-unicode collects its result here, from
 * xp3UnicodeNormalize() */
typedef struct {
    xp3FuncCall *call;
    xp3StrBuf buf;
} xp3NormalizedText;

static int
normalizedOutput(void *data, const xmlChar *bytes, size_t len) {
    xp3NormalizedText *text = data;

    return(xp3StrBufAppend(text->call, &text->buf, bytes, len));
}

/**
 * fn:normalize-unicode#1 and #2 (F&O 3.1, 5.4.6): a string in Unicode
 * normalization form NFC, NFD, NFKC or NFKD (UAX #15), as the second
 * argument names it, after normalize-space() and upper-case(); NFC
 * without it. The empty form returns the string as it is, and any
 * other raises FOCH0003, also FULLY-NORMALIZED. The empty sequence
 * gives the empty string, whatever the form. A byte that isn't UTF-8
 * is U+FFFD, which normalization leaves alone, so it is copied as it
 * is.
 *
 * @param call   the call
 * @param args   the string (xs:string?) and the form (xs:string)
 * @param count  1 or 2
 * @returns an xs:string, or NULL on error
 */
xp3Value *
xp3FnNormalizeUnicode(xp3FuncCall *call, xp3Value **args, int count) {
    const xmlChar *str = xp3FuncString(args[0]);
    size_t len = strlen((const char *) str);
    xp3UnicodeForm form = XP3_UNICODE_NFC;
    xp3NormalizedText text;
    int normalize = 1;
    int ret;

    if (xp3ValueCount(args[0]) == 0)
        return(newString(call, BAD_CAST "", 0));
    if (count == 2) {
        normalize = normalizationForm(call, xp3FuncString(args[1]), &form);
        if (normalize < 0)
            return(NULL);
    }
    if (xp3FuncBytes(call, len) < 0)
        return(NULL);
    if (!normalize)
        return(newString(call, str, len));
    text.call = call;
    xp3StrBufInit(&text.buf, "fn:normalize-unicode");
    ret = xp3UnicodeNormalize(str, len, form, normalizedOutput, &text);
    if (ret == XP3_UNICODE_NO_MEMORY)
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
    if (ret < 0) {
        xmlFree(text.buf.data);
        return(NULL);
    }
    return(xp3StrBufFinish(call, &text.buf));
}

/*
 * A string with each character replaced by its full upper-case or
 * lower-case mapping, which may be longer, as U+00DF becomes "SS".
 * Runs of characters that stay are copied at once. A byte that isn't
 * UTF-8 is U+FFFD, which has no mapping, so it is copied as it is.
 */
static xp3Value *
changeCase(xp3FuncCall *call, const xp3Value *arg, int upper,
           const char *name) {
    const xmlChar *str = xp3FuncString(arg);
    size_t len = strlen((const char *) str);
    size_t run = 0;
    size_t pos = 0;
    xp3StrBuf buf;

    if (xp3FuncBytes(call, len) < 0)
        return(NULL);
    xp3StrBufInit(&buf, name);
    while (pos < len) {
        size_t start = pos;
        int c = xp3NextChar(str, len, &pos);
        int mapped[XP3_UNICODE_CASE_MAX];
        xmlChar bytes[4 * XP3_UNICODE_CASE_MAX];
        size_t used = 0;
        int count;
        int i;

        if (upper)
            count = xp3UnicodeUpper(c, mapped);
        else
            count = xp3UnicodeLower(c, mapped);
        if ((count == 1) && (mapped[0] == c))
            continue;
        for (i = 0; i < count; i++)
            used += (size_t) xp3EncodeChar(mapped[i], bytes + used);
        if ((xp3StrBufAppend(call, &buf, str + run, start - run) < 0) ||
            (xp3StrBufAppend(call, &buf, bytes, used) < 0)) {
            xmlFree(buf.data);
            return(NULL);
        }
        run = pos;
    }
    if (xp3StrBufAppend(call, &buf, str + run, len - run) < 0) {
        xmlFree(buf.data);
        return(NULL);
    }
    return(xp3StrBufFinish(call, &buf));
}

/**
 * fn:upper-case#1 (F&O 3.1, 5.4.7): a string with each character
 * replaced by its full upper-case mapping, without tailoring for
 * languages, so U+00DF becomes "SS".
 *
 * @param call   the call
 * @param args   the string, xs:string?
 * @param count  1
 * @returns an xs:string, or NULL on error
 */
xp3Value *
xp3FnUpperCase(xp3FuncCall *call, xp3Value **args, int count) {
    (void) count;
    return(changeCase(call, args[0], 1, "fn:upper-case"));
}

/**
 * fn:lower-case#1 (F&O 3.1, 5.4.8): a string with each character
 * replaced by its full lower-case mapping, without tailoring for
 * languages or context, so U+0130 becomes "i" and U+0307, and U+03A3
 * becomes U+03C3 also at the end of a word.
 *
 * @param call   the call
 * @param args   the string, xs:string?
 * @param count  1
 * @returns an xs:string, or NULL on error
 */
xp3Value *
xp3FnLowerCase(xp3FuncCall *call, xp3Value **args, int count) {
    (void) count;
    return(changeCase(call, args[0], 0, "fn:lower-case"));
}

/*
 * A character of the map string of fn:translate, in 8 bytes, as the
 * map string may be long. Replacements are in the order of the map
 * string, and those past the end of the replacement string come after
 * them, so the replacement orders the entries of a character by their
 * position, as far as it matters.
 */
typedef struct {
    uint32_t from;
    uint32_t to;                /* the byte offset of its replacement in
                                 * the replacement string, or
                                 * XP3_TRANSLATE_REMOVE */
} xp3Translation;

/* The replacement of a character past the end of the replacement
 * string, which is removed; strings are shorter than this */
#define XP3_TRANSLATE_REMOVE UINT32_MAX

/* By character, then by position */
static int
compareTranslations(const void *a, const void *b) {
    const xp3Translation *left = a;
    const xp3Translation *right = b;

    if (left->from != right->from)
        return((left->from < right->from) ? -1 : 1);
    if (left->to != right->to)
        return((left->to < right->to) ? -1 : 1);
    return(0);
}

/* The translation of a character, or NULL if it has none */
static const xp3Translation *
findTranslation(const xp3Translation *map, size_t count, int c) {
    size_t low = 0;
    size_t high = count;

    while (low < high) {
        size_t mid = low + (high - low) / 2;

        if (map[mid].from == (uint32_t) c)
            return(&map[mid]);
        if (map[mid].from < (uint32_t) c)
            low = mid + 1;
        else
            high = mid;
    }
    return(NULL);
}

/*
 * The map string of fn:translate as a table sorted by character, each
 * with the character at the same position of the replacement string,
 * where the first position of a character counts. Reading the strings
 * is counted, and a step per entry for building and sorting the table,
 * before it is allocated. Sets *result to the table, NULL for an empty
 * map string, and *count to its length. Returns 0, or -1 after
 * recording LIMIT or NO_MEMORY.
 */
static int
translationTable(xp3FuncCall *call, const xmlChar *map,
                 const xmlChar *trans, xp3Translation **result,
                 size_t *count) {
    size_t mapLen = strlen((const char *) map);
    size_t transLen = strlen((const char *) trans);
    xp3Translation *table;
    size_t pos = 0;
    size_t transPos = 0;
    size_t chars = 0;
    size_t kept;
    size_t i;

    *result = NULL;
    *count = 0;
    if (xp3FuncBytes(call, (uint64_t) mapLen + transLen) < 0)
        return(-1);
    while (pos < mapLen) {
        xp3NextChar(map, mapLen, &pos);
        chars++;
    }
    if (chars == 0)
        return(0);
    if (xp3FuncSteps(call, chars) < 0)
        return(-1);
    if (chars > SIZE_MAX / sizeof(xp3Translation))
        table = NULL;
    else
        table = xmlMalloc(chars * sizeof(xp3Translation));
    if (table == NULL) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    for (i = 0, pos = 0; i < chars; i++) {
        table[i].from = (uint32_t) xp3NextChar(map, mapLen, &pos);
        table[i].to = XP3_TRANSLATE_REMOVE;
        if (transPos < transLen) {
            table[i].to = (uint32_t) transPos;
            xp3NextChar(trans, transLen, &transPos);
        }
    }
    qsort(table, chars, sizeof(xp3Translation), compareTranslations);
    for (i = 1, kept = 1; i < chars; i++) {
        if (table[i].from != table[kept - 1].from)
            table[kept++] = table[i];
    }
    *result = table;
    *count = kept;
    return(0);
}

/**
 * fn:translate#3 (F&O 3.1, 5.4.9): each character of a string that is
 * in the map string replaced by the character at the same position of
 * the replacement string, or removed if that is shorter. Characters
 * are looked up in a sorted table, so the time is linear in the string
 * and log-linear in the map.
 *
 * @param call   the call
 * @param args   the string (xs:string?), the map string and the
 *               replacement string (xs:string)
 * @param count  3
 * @returns an xs:string, or NULL on error
 */
xp3Value *
xp3FnTranslate(xp3FuncCall *call, xp3Value **args, int count) {
    const xmlChar *str = xp3FuncString(args[0]);
    const xmlChar *trans = xp3FuncString(args[2]);
    size_t len = strlen((const char *) str);
    size_t transLen = strlen((const char *) trans);
    xp3Translation *table;
    size_t entries;
    xp3StrBuf buf;
    size_t pos = 0;

    (void) count;
    if ((xp3FuncBytes(call, len) < 0) ||
        (translationTable(call, xp3FuncString(args[1]), trans, &table,
                          &entries) < 0))
        return(NULL);
    if (table == NULL)
        return(newString(call, str, len));
    xp3StrBufInit(&buf, "fn:translate");
    while (pos < len) {
        size_t start = pos;
        const xp3Translation *entry;
        int ret = 0;

        entry = findTranslation(table, entries, xp3NextChar(str, len, &pos));
        if (entry == NULL) {
            ret = xp3StrBufAppend(call, &buf, str + start, pos - start);
        } else if (entry->to != XP3_TRANSLATE_REMOVE) {
            size_t end = entry->to;

            xp3NextChar(trans, transLen, &end);
            ret = xp3StrBufAppend(call, &buf, trans + entry->to,
                                  end - entry->to);
        }
        if (ret < 0) {
            xmlFree(buf.data);
            xmlFree(table);
            return(NULL);
        }
    }
    xmlFree(table);
    return(xp3StrBufFinish(call, &buf));
}

/*
 * Substring matching
 */

/* The first two arguments as matched (matchedInit()). Returns 0, or
 * -1 after recording an error; matchedClear() is needed for both. */
static int
matchedPair(xp3FuncCall *call, xp3Value **args, xp3Matched *first,
            xp3Matched *second) {
    const xmlChar *str1 = xp3FuncString(args[0]);
    const xmlChar *str2 = xp3FuncString(args[1]);

    /* So that matchedClear(second) is safe if matchedInit(first) fails */
    second->copy = NULL;
    if (matchedInit(call, first, str1, strlen((const char *) str1)) < 0)
        return(-1);
    return(matchedInit(call, second, str2, strlen((const char *) str2)));
}

/*
 * Find the second string in the first, after resolving the collation,
 * for the functions of F&O 3.1, 5.5. The empty sequence is the empty
 * string, which every string contains at its start. Bytes that aren't
 * UTF-8 match as U+FFFD. Sets *start and *end to the byte offsets of
 * the match in the first string as it is. Returns 1 if found, 0 if
 * not, or -1 after recording an error.
 */
static int
findArgument(xp3FuncCall *call, xp3Value **args, int count, size_t *start,
             size_t *end) {
    const xmlChar *haystack = xp3FuncString(args[0]);
    xp3Matched hay;
    xp3Matched needle;
    xp3Collation collation;
    size_t at = 0;
    int found = -1;

    *start = 0;
    *end = 0;
    if (callCollation(call, args, count, 2, &collation) < 0)
        return(-1);
    if (matchedPair(call, args, &hay, &needle) == 0)
        found = findString(call, collation, hay.str, hay.len, needle.str,
                           needle.len, &at);
    if (found > 0) {
        *start = at;
        *end = at + needle.len;
        if (hay.copy != NULL) {
            size_t hayLen = strlen((const char *) haystack);

            *start = originalOffset(haystack, hayLen, *start);
            *end = originalOffset(haystack, hayLen, *end);
        }
    }
    matchedClear(&hay);
    matchedClear(&needle);
    return(found);
}

/**
 * fn:contains#2 and #3 (F&O 3.1, 5.5.1): whether the first string
 * contains the second. Every string contains the empty string.
 *
 * @param call   the call
 * @param args   the two strings (xs:string?) and the collation
 *               (xs:string)
 * @param count  2 or 3
 * @returns an xs:boolean, or NULL on error
 */
xp3Value *
xp3FnContains(xp3FuncCall *call, xp3Value **args, int count) {
    size_t start;
    size_t end;
    int found = findArgument(call, args, count, &start, &end);

    if (found < 0)
        return(NULL);
    return(xp3FuncAtomic(call, xp3AtomicNewBoolean(found)));
}

/**
 * fn:starts-with#2 and #3 (F&O 3.1, 5.5.2): whether the first string
 * starts with the second.
 *
 * @param call   the call
 * @param args   the two strings (xs:string?) and the collation
 *               (xs:string)
 * @param count  2 or 3
 * @returns an xs:boolean, or NULL on error
 */
xp3Value *
xp3FnStartsWith(xp3FuncCall *call, xp3Value **args, int count) {
    xp3Matched str;
    xp3Matched prefix;
    xp3Collation collation;
    xp3Value *result = NULL;

    if (callCollation(call, args, count, 2, &collation) < 0)
        return(NULL);
    if (matchedPair(call, args, &str, &prefix) == 0)
        result = xp3FuncAtomic(call, xp3AtomicNewBoolean(
            (prefix.len <= str.len) &&
            bytesEqual(collation, str.str, prefix.str, prefix.len)));
    matchedClear(&str);
    matchedClear(&prefix);
    return(result);
}

/**
 * fn:ends-with#2 and #3 (F&O 3.1, 5.5.3): whether the first string
 * ends with the second.
 *
 * @param call   the call
 * @param args   the two strings (xs:string?) and the collation
 *               (xs:string)
 * @param count  2 or 3
 * @returns an xs:boolean, or NULL on error
 */
xp3Value *
xp3FnEndsWith(xp3FuncCall *call, xp3Value **args, int count) {
    xp3Matched str;
    xp3Matched suffix;
    xp3Collation collation;
    xp3Value *result = NULL;

    if (callCollation(call, args, count, 2, &collation) < 0)
        return(NULL);
    if (matchedPair(call, args, &str, &suffix) == 0)
        result = xp3FuncAtomic(call, xp3AtomicNewBoolean(
            (suffix.len <= str.len) &&
            bytesEqual(collation, str.str + str.len - suffix.len,
                       suffix.str, suffix.len)));
    matchedClear(&str);
    matchedClear(&suffix);
    return(result);
}

/**
 * fn:substring-before#2 and #3 (F&O 3.1, 5.5.4): the part of the first
 * string before the first occurrence of the second, or the empty
 * string if there is none.
 *
 * @param call   the call
 * @param args   the two strings (xs:string?) and the collation
 *               (xs:string)
 * @param count  2 or 3
 * @returns an xs:string, or NULL on error
 */
xp3Value *
xp3FnSubstringBefore(xp3FuncCall *call, xp3Value **args, int count) {
    size_t start;
    size_t end;
    int found = findArgument(call, args, count, &start, &end);

    if (found < 0)
        return(NULL);
    return(newString(call, xp3FuncString(args[0]), start));
}

/**
 * fn:substring-after#2 and #3 (F&O 3.1, 5.5.5): the part of the first
 * string after the first occurrence of the second, or the empty string
 * if there is none. After the empty string comes the whole string.
 *
 * @param call   the call
 * @param args   the two strings (xs:string?) and the collation
 *               (xs:string)
 * @param count  2 or 3
 * @returns an xs:string, or NULL on error
 */
xp3Value *
xp3FnSubstringAfter(xp3FuncCall *call, xp3Value **args, int count) {
    const xmlChar *str = xp3FuncString(args[0]);
    size_t start;
    size_t end;
    int found = findArgument(call, args, count, &start, &end);

    if (found < 0)
        return(NULL);
    if (!found)
        return(newString(call, BAD_CAST "", 0));
    return(newString(call, str + end, strlen((const char *) str) - end));
}

/*
 * Splitting strings
 */

/**
 * fn:tokenize#1 (F&O 3.1, 5.6.5): the parts of a string between
 * whitespace, without empty ones, as tokenize(normalize-space($input),
 * ' ') gives them.
 *
 * @param call   the call
 * @param args   the string, xs:string?
 * @param count  1
 * @returns the xs:string values, or NULL on error
 */
xp3Value *
xp3FnTokenize(xp3FuncCall *call, xp3Value **args, int count) {
    const xmlChar *str = xp3FuncString(args[0]);
    xp3SeqBuilder builder;

    (void) count;
    /* The string is read, and its tokens together are no longer */
    if (xp3FuncBytes(call, 2 * (uint64_t) strlen((const char *) str)) < 0)
        return(NULL);
    xp3FuncBuilderInit(call, &builder);
    while (*str != 0) {
        const xmlChar *start;
        xp3Atomic *token;

        while (isSpace(*str))
            str++;
        if (*str == 0)
            break;
        start = str;
        while ((*str != 0) && !isSpace(*str))
            str++;
        token = xp3AtomicNewString(XP3_TYPE_STRING, start,
                                   (size_t) (str - start));
        if (token == NULL) {
            xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
            goto error;
        }
        if ((xp3FuncBuilderAdd(call, &builder,
                               xp3ItemFromAtomic(token)) < 0) ||
            (xp3FuncSteps(call, 1) < 0))
            goto error;
    }
    return(xp3FuncBuilderFinish(call, &builder));

error:
    xp3SeqBuilderClear(&builder);
    return(NULL);
}

/*
 * Functions on URIs
 */

/* The characters below U+0080 that a URI function leaves as they are;
 * it escapes all others */
typedef enum {
    XP3_URI_UNRESERVED,         /* fn:encode-for-uri */
    XP3_URI_IRI,                /* fn:iri-to-uri */
    XP3_URI_PRINTABLE           /* fn:escape-html-uri */
} xp3UriKeep;

static int
uriKeeps(xp3UriKeep keep, int c) {
    switch (keep) {
        case XP3_URI_UNRESERVED:
            /* The unreserved characters of RFC 3986, section 2.3 */
            return(((c >= 'A') && (c <= 'Z')) ||
                   ((c >= 'a') && (c <= 'z')) ||
                   ((c >= '0') && (c <= '9')) || (c == '-') ||
                   (c == '_') || (c == '.') || (c == '~'));
        case XP3_URI_IRI:
            /* Printable ASCII but space and the characters invalid in
             * an IRI; "%" stays, so the function is idempotent */
            return((c > 0x20) && (c < 0x7F) && (c != '<') && (c != '>') &&
                   (c != '"') && (c != '{') && (c != '}') && (c != '|') &&
                   (c != '\\') && (c != '^') && (c != '`'));
        default:
            return((c >= 0x20) && (c < 0x7F));
    }
}

/*
 * A string with every character a URI function doesn't keep replaced
 * by %HH for each byte of its UTF-8 form, in uppercase hex. A byte
 * that isn't UTF-8 is the character U+FFFD, so it becomes %EF%BF%BD.
 * Runs of characters kept are copied at once.
 */
static xp3Value *
escapeUri(xp3FuncCall *call, const xp3Value *arg, xp3UriKeep keep,
          const char *name) {
    static const char hex[] = "0123456789ABCDEF";
    const xmlChar *str = xp3FuncString(arg);
    size_t len = strlen((const char *) str);
    size_t run = 0;
    size_t pos = 0;
    xp3StrBuf buf;

    if (xp3FuncBytes(call, len) < 0)
        return(NULL);
    xp3StrBufInit(&buf, name);
    while (pos < len) {
        size_t start = pos;
        int c = xp3NextChar(str, len, &pos);
        xmlChar bytes[4];
        xmlChar escaped[12];    /* "%HH" for each of up to 4 UTF-8 bytes */
        int count;
        int i;

        if ((c < 0x80) && uriKeeps(keep, c))
            continue;
        count = xp3EncodeChar(c, bytes);
        for (i = 0; i < count; i++) {
            escaped[3 * i] = '%';
            escaped[3 * i + 1] = (xmlChar) hex[bytes[i] >> 4];
            escaped[3 * i + 2] = (xmlChar) hex[bytes[i] & 0xF];
        }
        if ((xp3StrBufAppend(call, &buf, str + run, start - run) < 0) ||
            (xp3StrBufAppend(call, &buf, escaped,
                             (size_t) (3 * count)) < 0)) {
            xmlFree(buf.data);
            return(NULL);
        }
        run = pos;
    }
    if (xp3StrBufAppend(call, &buf, str + run, len - run) < 0) {
        xmlFree(buf.data);
        return(NULL);
    }
    return(xp3StrBufFinish(call, &buf));
}

/**
 * fn:encode-for-uri#1 (F&O 3.1, 6.2): a string with every character
 * but the unreserved ones of RFC 3986 percent-encoded, "%" too, for
 * use in a path segment.
 *
 * @param call   the call
 * @param args   the string, xs:string?
 * @param count  1
 * @returns an xs:string, or NULL on error
 */
xp3Value *
xp3FnEncodeForUri(xp3FuncCall *call, xp3Value **args, int count) {
    (void) count;
    return(escapeUri(call, args[0], XP3_URI_UNRESERVED,
                     "fn:encode-for-uri"));
}

/**
 * fn:iri-to-uri#1 (F&O 3.1, 6.3): an IRI converted to a URI as RFC
 * 3987, section 3.1 does, with the characters outside x21 to x7E and
 * those invalid in an IRI, such as space and "<", percent-encoded. It
 * doesn't check that the string is an IRI.
 *
 * @param call   the call
 * @param args   the string, xs:string?
 * @param count  1
 * @returns an xs:string, or NULL on error
 */
xp3Value *
xp3FnIriToUri(xp3FuncCall *call, xp3Value **args, int count) {
    (void) count;
    return(escapeUri(call, args[0], XP3_URI_IRI, "fn:iri-to-uri"));
}

/**
 * fn:escape-html-uri#1 (F&O 3.1, 6.4): a string with every character
 * outside printable ASCII, codepoints 32 to 126, percent-encoded, as
 * HTML user agents treat URI attribute values.
 *
 * @param call   the call
 * @param args   the string, xs:string?
 * @param count  1
 * @returns an xs:string, or NULL on error
 */
xp3Value *
xp3FnEscapeHtmlUri(xp3FuncCall *call, xp3Value **args, int count) {
    (void) count;
    return(escapeUri(call, args[0], XP3_URI_PRINTABLE,
                     "fn:escape-html-uri"));
}

/*
 * Resolving URIs
 *
 * fn:resolve-uri goes through libxml2's URI parser and xmlBuildURI(),
 * so it accepts what libxml2 accepts: URI references as RFC 3986
 * writes them. An IRI with characters outside ASCII, or a LEIRI with
 * spaces, is FORG0002, and the result is what libxml2 builds, also
 * where that differs from RFC 3986, 5.2 (doc/DESIGN.md 6.3).
 */

#if LIBXML_VERSION < 21300
/*
 * Parsing and resolving URIs before libxml2 2.13, which has neither
 * xmlParseURISafe() nor xmlBuildURISafe(). xmlParseURI() and
 * xmlBuildURI() return NULL for a failed allocation and for an invalid
 * reference alike, xmlParseURI() can even return a URI after an
 * allocation inside it failed, and xmlBuildURI() loses some failures
 * without a trace. This block goes once 2.13 is the oldest version
 * supported.
 */

/*
 * Whether libxml2 recorded a failed allocation as the last error of
 * the thread, before libxml2 2.13. xmlParseURI() and xmlBuildURI()
 * record each failure they report as XML_ERR_NO_MEMORY. The caller
 * resets the last error with xmlResetLastError() first.
 */
static int
lastErrorIsNoMemory(void) {
    const xmlError *error = xmlGetLastError();

    return((error != NULL) && (error->code == XML_ERR_NO_MEMORY));
}

/*
 * xp3UriParse() before libxml2 2.13: xmlParseURI(), with a failed
 * allocation found by the last error, which this resets and so clears
 * for the application, as any libxml2 call that fails would.
 */
static int
legacyUriParse(const xmlChar *str, xmlURIPtr *uri) {
    xmlResetLastError();
    *uri = xmlParseURI((const char *) str);
    if (lastErrorIsNoMemory()) {
        xmlFreeURI(*uri);
        *uri = NULL;
        return(-1);
    }
    if (*uri == NULL)
        return(1);
    return(0);
}

/* Whether two parts of URIs are equal: both absent, or the same, before
 * libxml2 2.13 */
static int
legacySamePart(const char *part1, const char *part2) {
    if ((part1 == NULL) || (part2 == NULL))
        return(part1 == part2);
    return(strcmp(part1, part2) == 0);
}

/*
 * The URI that xmlBuildURI() built, with the server of its authority
 * replaced by "h", to be parsed again, before libxml2 2.13. 2.9 stores
 * the server decoded, and xmlSaveUri() writes it as it is stored, not
 * encoded again: //h%2Fx/p gives http://h/x/p, which parses with the
 * server "h" and the path "/x/p", and //%5B/x gives http://[/x, which
 * doesn't parse. So the server is checked as a string where
 * xmlSaveUri() writes it: after the scheme and ":", "//", and the user
 * up to its "@", which a user written encoded doesn't contain. Returns
 * 0, 1 if the server isn't there, or -1 if memory ran out.
 */
static int
legacyMaskServer(const xmlChar *built, const char *scheme,
                 const xmlURI *authority, xmlChar **masked) {
    const char *cur = (const char *) built;
    size_t serverLen = strlen(authority->server);
    size_t prefixLen;
    size_t restLen;

    *masked = NULL;
    if (scheme != NULL) {
        size_t schemeLen = strlen(scheme);

        if ((strncmp(cur, scheme, schemeLen) != 0) ||
            (cur[schemeLen] != ':'))
            return(1);
        cur += schemeLen + 1;
    }
    if (strncmp(cur, "//", 2) != 0)
        return(1);
    cur += 2;
    if (authority->user != NULL) {
        cur = strchr(cur, '@');
        if (cur == NULL)
            return(1);
        cur++;
    }
    if (strncmp(cur, authority->server, serverLen) != 0)
        return(1);

    prefixLen = cur - (const char *) built;
    restLen = strlen(cur + serverLen);
    *masked = xmlMalloc(prefixLen + 1 + restLen + 1);
    if (*masked == NULL)
        return(-1);
    memcpy(*masked, built, prefixLen);
    (*masked)[prefixLen] = 'h';
    memcpy(*masked + prefixLen + 1, cur + serverLen, restLen + 1);
    return(0);
}

/*
 * Whether a URI that xmlBuildURI() built from a relative reference and
 * a base, before libxml2 2.13, has every part that RFC 3986, 5.2.2
 * takes from them. xmlBuildURI() copies the parts with xmlMemStrdup()
 * and neither checks nor reports the copies, so a failed copy leaves
 * its part out, without a last error. The URI is parsed again and
 * compared with the reference and the base:
 *
 * - the scheme of the base;
 * - the authority (server, user and port) of the reference if it has
 *   one, else of the base;
 * - the query of the reference, or of the base if the reference has
 *   no authority, path or query;
 * - the fragment of the reference;
 * - a path where it is copied: the path of the reference if it has an
 *   authority or starts with "/", the path of the base if the
 *   reference has neither authority nor path. A merged path is built
 *   with an allocation that libxml2 does report, and it can come out
 *   empty, as for ".." against http://h, which 2.9 resolves to
 *   http://h without a path, so it isn't checked.
 *
 * Parts are compared for equality, not presence, because the query
 * has two copies, raw and decoded. The server is the exception: it is
 * checked where it is written, and replaced before parsing
 * (legacyMaskServer()). A result that doesn't parse again is kept:
 * leaving a part out doesn't make a URI that parses one that doesn't.
 * An absolute reference is copied whole, with a failure that libxml2
 * reports. Returns 1, 0 if a part is missing or differs, or -1 if
 * memory ran out.
 */
static int
legacyBuiltUriComplete(const xmlChar *relative, const xmlChar *base,
                       const xmlChar *built) {
    xmlURIPtr ref = NULL;
    xmlURIPtr bas = NULL;
    xmlURIPtr res = NULL;
    xmlChar *masked = NULL;
    const xmlURI *authority;
    const xmlURI *query;
    int needsPath;
    int ret;

    ret = legacyUriParse(relative, &ref);
    if (ret == 0)
        ret = legacyUriParse(base, &bas);
    if (ret != 0) {
        /* Nothing to compare with: the callers parsed both before */
        ret = (ret < 0) ? -1 : 1;
        goto done;
    }
    if (ref->scheme != NULL) {
        ret = 1;
        goto done;
    }

    authority = bas;
    if ((ref->server != NULL) || (ref->authority != NULL))
        authority = ref;
    if (authority->server != NULL) {
        ret = legacyMaskServer(built, bas->scheme, authority, &masked);
        if (ret != 0) {
            ret = (ret < 0) ? -1 : 0;
            goto done;
        }
        built = masked;
    }
    ret = legacyUriParse(built, &res);
    if (ret != 0) {
        ret = (ret < 0) ? -1 : 1;
        goto done;
    }

    query = ref;
    if ((authority == bas) && (ref->path == NULL) &&
        (ref->query == NULL) && (ref->query_raw == NULL))
        query = bas;
    if (authority == ref)
        needsPath = (ref->path != NULL);
    else if (ref->path == NULL)
        needsPath = (bas->path != NULL);
    else
        needsPath = (ref->path[0] == '/');
    ret = legacySamePart(res->scheme, bas->scheme) &&
          legacySamePart(res->authority, authority->authority) &&
          ((res->server == NULL) == (authority->server == NULL)) &&
          legacySamePart(res->user, authority->user) &&
          (res->port == authority->port) &&
          legacySamePart(res->query, query->query) &&
          legacySamePart(res->query_raw, query->query_raw) &&
          legacySamePart(res->fragment, ref->fragment) &&
          ((res->path != NULL) || !needsPath);

done:
    xmlFreeURI(ref);
    xmlFreeURI(bas);
    xmlFreeURI(res);
    xmlFree(masked);
    return(ret);
}

/*
 * xp3UriBuild() before libxml2 2.13: xmlBuildURI(), with a failed
 * allocation found by the last error, which this resets, as
 * legacyUriParse() does, and by checking the result for the parts
 * that a failed copy leaves out (legacyBuiltUriComplete()).
 */
static int
legacyUriBuild(const xmlChar *relative, const xmlChar *base,
               xmlChar **resolved) {
    xmlResetLastError();
    *resolved = xmlBuildURI(relative, base);
    if (lastErrorIsNoMemory())
        goto no_memory;
    if (*resolved == NULL)
        return(1);
    if (legacyBuiltUriComplete(relative, base, *resolved) <= 0)
        goto no_memory;
    return(0);

no_memory:
    xmlFree(*resolved);
    *resolved = NULL;
    return(-1);
}
#endif /* LIBXML_VERSION < 21300 */

/**
 * Parse a URI reference (RFC 3986) with libxml2: xmlParseURISafe()
 * from libxml2 2.13 on, which tells a failed allocation from an
 * invalid reference, or legacyUriParse() before.
 *
 * @param str  the string
 * @param uri  set to the parsed URI, to be freed with xmlFreeURI(), or
 *             to NULL on failure
 * @returns 0, 1 if the string is not a URI reference, or -1 if memory
 *          ran out
 */
int
xp3UriParse(const xmlChar *str, xmlURIPtr *uri) {
#if LIBXML_VERSION >= 21300
    return(xmlParseURISafe((const char *) str, uri));
#else
    return(legacyUriParse(str, uri));
#endif
}

/**
 * Resolve a relative reference against a base with libxml2, both
 * parsed by xp3UriParse() before, the base with a scheme:
 * xmlBuildURISafe() from libxml2 2.13 on, or legacyUriBuild() before.
 *
 * @param relative  the reference
 * @param base      the base URI
 * @param resolved  set to the result, to be freed, or to NULL on
 *                  failure
 * @returns 0, 1 if libxml2 failed for another reason, or -1 if memory
 *          ran out
 */
int
xp3UriBuild(const xmlChar *relative, const xmlChar *base,
            xmlChar **resolved) {
#if LIBXML_VERSION >= 21300
    return(xmlBuildURISafe(relative, base, resolved));
#else
    return(legacyUriBuild(relative, base, resolved));
#endif
}

/**
 * Check whether an absolute URI is hierarchical (RFC 3986, 1.2.3): the
 * part after its scheme starts with "/", for an authority or an
 * absolute path. urn:x:y and mailto:a@example.com are not.
 *
 * @param uri     the URI
 * @param scheme  its scheme, as xp3UriParse() found it
 * @returns 1 if it is hierarchical, 0 otherwise
 */
int
xp3UriIsHierarchical(const xmlChar *uri, const char *scheme) {
    size_t afterColon = strlen(scheme) + 1;

    return(uri[afterColon] == '/');
}

/* A URI as the result, an xs:anyURI checked against the byte limit of
 * a fold and counted as made */
static xp3Value *
anyUriResult(xp3FuncCall *call, const xmlChar *uri) {
    size_t len = strlen((const char *) uri);

    if (xp3FuncStringFits(call, len) < 0)
        return(NULL);
    if (xp3FuncBytes(call, len) < 0)
        return(NULL);
    return(xp3FuncAtomic(call, xp3AtomicNewString(XP3_TYPE_ANY_URI, uri,
                                                  len)));
}

/*
 * Check the base URI of fn:resolve-uri (F&O 3.1, 6.1): libxml2 parses
 * it, it has a scheme, it is hierarchical and it has no fragment
 * identifier. Returns 0, or -1 after recording FORG0002 or NO_MEMORY.
 */
static int
checkBaseUri(xp3FuncCall *call, const xmlChar *base) {
    const char *problem = NULL;
    xmlURIPtr parsed;
    int ret = xp3UriParse(base, &parsed);

    if (ret < 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    if (ret > 0)
        problem = "is not a valid URI";
    else if (parsed->scheme == NULL)
        problem = "is not absolute";
    else if (parsed->fragment != NULL)
        problem = "has a fragment identifier";
    else if (!xp3UriIsHierarchical(base, parsed->scheme))
        problem = "is not hierarchical";
    xmlFreeURI(parsed);
    if (problem == NULL)
        return(0);
    xp3FuncError(call, XP3_ERR_FORG0002, "the base URI \"%.40s\" of "
                 "fn:resolve-uri %s", (const char *) base, problem);
    return(-1);
}

/*
 * Whether a reference that libxml2 parses is absolute: it has a scheme.
 * Returns 1, 0, or -1 after recording FORG0002 for a string that is
 * not a URI reference, or NO_MEMORY.
 */
static int
isAbsoluteReference(xp3FuncCall *call, const xmlChar *relative) {
    xmlURIPtr parsed;
    int absolute;
    int ret = xp3UriParse(relative, &parsed);

    if (ret < 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    if (ret > 0) {
        xp3FuncError(call, XP3_ERR_FORG0002, "\"%.40s\" is not a valid "
                     "URI reference", (const char *) relative);
        return(-1);
    }
    absolute = (parsed->scheme != NULL);
    xmlFreeURI(parsed);
    return(absolute);
}

/**
 * fn:resolve-uri#1 and #2 (F&O 3.1, 6.1): a relative reference resolved
 * against a base URI, the static base URI for #1, with libxml2's
 * xmlBuildURI(). The empty sequence gives the empty sequence, and an
 * absolute reference is returned unchanged, whatever the base. Errors:
 * FORG0002 for a reference libxml2 can't parse, and for a base that it
 * can't parse, that has no scheme, that is not hierarchical or that
 * has a fragment identifier; FONS0005 for #1 without a static base URI.
 *
 * @param call   the call
 * @param args   $relative (xs:string?) and $base (xs:string)
 * @param count  1 or 2
 * @returns an xs:anyURI or the empty sequence, or NULL on error
 */
xp3Value *
xp3FnResolveUri(xp3FuncCall *call, xp3Value **args, int count) {
    const xmlChar *relative;
    const xmlChar *base;
    xmlChar *resolved;
    xp3Value *result;
    int ret;

    if (xp3ValueCount(args[0]) == 0)
        return(xp3ValueEmpty());
    relative = xp3FuncString(args[0]);
    if (xp3FuncBytes(call, strlen((const char *) relative)) < 0)
        return(NULL);
    ret = isAbsoluteReference(call, relative);
    if (ret < 0)
        return(NULL);
    if (ret > 0)
        return(anyUriResult(call, relative));

    if (count == 2) {
        base = xp3FuncString(args[1]);
    } else {
        base = xp3FuncBaseUri(call);
        if (base == NULL) {
            xp3FuncError(call, XP3_ERR_FONS0005, "there is no static base "
                         "URI to resolve \"%.40s\" against",
                         (const char *) relative);
            return(NULL);
        }
    }
    if (xp3FuncBytes(call, strlen((const char *) base)) < 0)
        return(NULL);
    if (checkBaseUri(call, base) < 0)
        return(NULL);

    ret = xp3UriBuild(relative, base, &resolved);
    if (ret < 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(NULL);
    }
    if (ret > 0) {
        xp3FuncError(call, XP3_ERR_FORG0009, "\"%.40s\" can't be resolved "
                     "against \"%.40s\"", (const char *) relative,
                     (const char *) base);
        return(NULL);
    }
    result = anyUriResult(call, resolved);
    xmlFree(resolved);
    return(result);
}

/**
 * fn:static-base-uri#0 (F&O 3.1, 15.9): the static base URI, as
 * xp3SetBaseURI() set it on the static context the expression was
 * compiled with, or the empty sequence if it has none.
 *
 * @param call   the call
 * @param args   none
 * @param count  0
 * @returns an xs:anyURI or the empty sequence, or NULL on error
 */
xp3Value *
xp3FnStaticBaseUri(xp3FuncCall *call, xp3Value **args, int count) {
    const xmlChar *base = xp3FuncBaseUri(call);

    (void) args;
    (void) count;
    if (base == NULL)
        return(xp3ValueEmpty());
    return(anyUriResult(call, base));
}
