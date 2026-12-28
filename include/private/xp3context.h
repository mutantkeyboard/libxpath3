/**
 * @file
 *
 * @brief Static context (internal)
 *
 * @copyright Copyright (C) 2026 Antonio Nešić (nesic.antonio@gmail.com).
 * See COPYING for the status of this software.
 *
 * @author Antonio Nešić (nesic.antonio@gmail.com)
 */

#ifndef XP3_XP3CONTEXT_H
#define XP3_XP3CONTEXT_H

#include <stddef.h>

#include <libxml/hash.h>
#include <libxml/xmlstring.h>

#include <libxpath3/xpath3.h>

/* Namespaces bound in every new static context */
#define XP3_NS_XML   "http://www.w3.org/XML/1998/namespace"
#define XP3_NS_XS    "http://www.w3.org/2001/XMLSchema"
#define XP3_NS_XSI   "http://www.w3.org/2001/XMLSchema-instance"
#define XP3_NS_FN    "http://www.w3.org/2005/xpath-functions"
#define XP3_NS_MATH  "http://www.w3.org/2005/xpath-functions/math"
#define XP3_NS_MAP   "http://www.w3.org/2005/xpath-functions/map"
#define XP3_NS_ARRAY "http://www.w3.org/2005/xpath-functions/array"

/* Reserved for namespace declarations, never in names */
#define XP3_NS_XMLNS "http://www.w3.org/2000/xmlns/"

/* Reserved by XQuery 3.1, 4.18, like xml, xs, xsi, fn, math, map and
 * array: no extension function can be in these namespaces */
#define XP3_NS_XQUERY "http://www.w3.org/2012/xquery"

/* Default limit on the length of an expression, in bytes */
#define XP3_DEFAULT_MAX_EXPR_LENGTH (1024 * 1024)
/* Default XPath version */
#define XP3_DEFAULT_LANGUAGE_LEVEL XP3_XPATH_31


/* Default limit on parser nesting. The deepest expressions it accepts
 * must parse, compile and evaluate in 1 MB of stack with a margin,
 * with every compiler (doc/DESIGN.md 7.3, test/teststack.c). Fuzzing
 * uses libxml2's fuzzing value of XPATH_MAX_RECURSION_DEPTH, well
 * below, as sanitizers make the frames about three times larger. */
#ifdef FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION
  #define XP3_DEFAULT_MAX_PARSE_DEPTH 500
#else
  #define XP3_DEFAULT_MAX_PARSE_DEPTH 2000
#endif

/* The most nodes on a path from the root of a tree to a leaf. The
 * parse limit bounds the parser's recursion, not the depth of the tree
 * it builds; analysis, folding and evaluation recurse once per level
 * of the tree, and the deepest tree must fit in the same stack as the
 * parser (doc/DESIGN.md 7.3, test/teststack.c). Fuzzing scales it
 * down as the parse limit. */
#ifdef FUZZING_BUILD_MODE_UNSAFE_FOR_PRODUCTION
  #define XP3_MAX_TREE_DEPTH 362
#else
  #define XP3_MAX_TREE_DEPTH 1450
#endif

/* The most decimal formats one static context declares, the unnamed
 * one included (xp3DeclareDecimalFormat()) */
#define XP3_MAX_DECIMAL_FORMATS 256

/* The longest infinity or NaN string of a decimal format, in bytes */
#define XP3_MAX_DECIMAL_FORMAT_STRING 256

/*
 * A decimal format (XPath 3.1, 2.1.1; F&O 3.1, 4.7.1): the code point
 * of each property that is one character, and the two strings. In the
 * static context the names and strings live in one allocation with the
 * format; in a compiled expression, in its tree.
 */
typedef struct {
    const xmlChar *uri;         /* NULL for no namespace */
    const xmlChar *name;        /* NULL for the unnamed format */
    int decimalSeparator;
    int groupingSeparator;
    int exponentSeparator;
    int minusSign;
    int percent;
    int perMille;
    int zeroDigit;              /* the first of the ten digits */
    int digit;                  /* the optional digit */
    int patternSeparator;
    const xmlChar *infinity;
    const xmlChar *nan;
} xp3DecimalFormat;

/* The decimal formats a compiled expression keeps, in its tree */
typedef struct {
    const xp3DecimalFormat *formats;
    int count;
} xp3DecimalFormats;

struct _xp3StaticContext {
    xp3LanguageLevel level;     /* accepted XPath version */
    xmlHashTable *namespaces;   /* prefix -> namespace URI (xmlChar *) */
    xmlChar *defaultElementNs;  /* for element and type names, or NULL */
    xmlChar *baseUri;           /* the static base URI, absolute, or
                                 * NULL for none (xp3SetBaseURI()) */
    xmlHashTable *variables;    /* (local name, URI) of declared
                                 * variables, or NULL if none */
    xmlHashTable *functions;    /* (local name, URI) -> the
                                 * xp3ExtFunction of each registered
                                 * arity, chained by next, or NULL if
                                 * none */
    xp3DecimalFormat **decimalFormats; /* the declared formats, each
                                 * one allocation, or NULL if none */
    int decimalFormatCount;
    size_t maxExprLength;       /* compile-time limit, in bytes */
    int maxParseDepth;          /* compile-time limit on nesting */
    int noOptimize;             /* internal, for tests and the QT3
                                 * runner: no folding or path rewrites */
};

const xmlChar *
xp3StaticContextLookupNs(const xp3StaticContext *ctx, const xmlChar *prefix);

/* Called for each namespace binding of a static context */
typedef void (*xp3NsScanner)(const xmlChar *prefix, const xmlChar *uri,
                             void *data);

void
xp3StaticContextScanNs(const xp3StaticContext *ctx, xp3NsScanner scan,
                       void *data);

int
xp3StaticContextHasVariable(const xp3StaticContext *ctx, const xmlChar *uri,
                            const xmlChar *localName);

struct _xp3ExtFunction;

const struct _xp3ExtFunction *
xp3StaticContextFunctions(const xp3StaticContext *ctx, const xmlChar *uri,
                          const xmlChar *localName);

/* Called for each extension function of a static context */
typedef void (*xp3FuncScanner)(const struct _xp3ExtFunction *func,
                               void *data);

void
xp3StaticContextScanFunctions(const xp3StaticContext *ctx,
                              xp3FuncScanner scan, void *data);

/* A hash table with a dictionary of its own for its names */
xmlHashTable *
xp3HashCreate(void);

const xp3DecimalFormat *
xp3DecimalFormatFind(const xp3DecimalFormats *formats, const xmlChar *uri,
                     const xmlChar *name);

#endif /* XP3_XP3CONTEXT_H */
