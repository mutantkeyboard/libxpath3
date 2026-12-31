/*
 * testfunc.c: tests for the table of built-in functions
 *
 * The counts and language levels below come from the W3C
 * specifications that codegen/genFunctions.py reads. If they change,
 * the table was regenerated from different input.
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <limits.h>
#include <stdio.h>
#include <string.h>

#include <libxml/parser.h>

#include "private/xp3context.h"
#include "private/xp3func.h"
#include "private/xp3static.h"
#include "testtap.h"

static void
check(int cond, const char *what) {
    xp3TestCheck(cond, what);
}

#define FN BAD_CAST XP3_NS_FN
#define MATH BAD_CAST XP3_NS_MATH
#define MAP BAD_CAST XP3_NS_MAP
#define ARRAY BAD_CAST XP3_NS_ARRAY

static const xp3FuncInfo *
lookup(const xmlChar *uri, const char *name, int arity,
       xp3LanguageLevel level) {
    return(xp3FuncLookup(uri, BAD_CAST name, arity, level));
}

/*
 * The table: sorted for the binary search, no duplicates, and every
 * entry found by a lookup at its own level but not below it.
 */
static void
testTable(void) {
    static const char *const prefixes[] = { "fn", "math", "map", "array" };
    size_t count = xp3FuncCount();
    size_t perLevel[3] = { 0, 0, 0 };
    size_t i;

    check(count == 273, "273 signatures");
    for (i = 0; i < count; i++) {
        const xp3FuncInfo *info = xp3FuncAt(i);
        const xp3FuncInfo *found;
        const xmlChar *uri = xp3FuncNamespaceUri(info->ns);
        char what[200];

        if (i > 0) {
            const xp3FuncInfo *prev = xp3FuncAt(i - 1);
            int cmp = (int) prev->ns - (int) info->ns;

            if (cmp == 0)
                cmp = strcmp(prev->name, info->name);
            if (cmp == 0)
                cmp = prev->arity - info->arity;
            snprintf(what, sizeof(what), "table sorted at %s#%d",
                     info->name, info->arity);
            check(cmp < 0, what);
        }

        snprintf(what, sizeof(what), "lookup of %s", info->signature);
        found = xp3FuncLookup(uri, BAD_CAST info->name, info->arity,
                              info->level);
        check(found == info, what);
        if (info->level == XP3_XPATH_30)
            found = xp3FuncLookup(uri, BAD_CAST info->name, info->arity,
                                  XP3_XPATH_20);
        else if (info->level == XP3_XPATH_31)
            found = xp3FuncLookup(uri, BAD_CAST info->name, info->arity,
                                  XP3_XPATH_30);
        else
            found = NULL;
        snprintf(what, sizeof(what), "%s not below its level",
                 info->signature);
        check(found == NULL, what);

        snprintf(what, sizeof(what), "%s:%s(", prefixes[info->ns],
                 info->name);
        check(strncmp(info->signature, what, strlen(what)) == 0,
              info->signature);

        switch (info->level) {
            case XP3_XPATH_20: perLevel[0]++; break;
            case XP3_XPATH_30: perLevel[1]++; break;
            case XP3_XPATH_31: perLevel[2]++; break;
            default: check(0, "valid level"); break;
        }
    }
    check(perLevel[0] == 152, "152 signatures in XPath 2.0");
    check(perLevel[1] == 64, "64 more in XPath 3.0");
    check(perLevel[2] == 57, "57 more in XPath 3.1");
    check(xp3FuncAt(count) == NULL, "index out of range");
}

static void
testLookup(void) {
    const xp3FuncInfo *info;

    info = lookup(FN, "substring", 2, XP3_XPATH_31);
    check((info != NULL) && (info->arity == 2) &&
          (strcmp(info->signature, "fn:substring($sourceString as "
                  "xs:string?, $start as xs:double) as xs:string") == 0),
          "fn:substring#2");
    check(lookup(FN, "substring", 3, XP3_XPATH_20) != NULL,
          "fn:substring#3");
    check(lookup(FN, "substring", 1, XP3_XPATH_31) == NULL,
          "no fn:substring#1");
    check(lookup(FN, "substring", 4, XP3_XPATH_31) == NULL,
          "no fn:substring#4");

    /* First and last entries, the edges of the binary search */
    check(lookup(FN, "QName", 2, XP3_XPATH_20) == xp3FuncAt(0),
          "fn:QName is first");
    check(lookup(ARRAY, "tail", 1, XP3_XPATH_31) ==
          xp3FuncAt(xp3FuncCount() - 1), "array:tail is last");
    check(lookup(FN, "qname", 2, XP3_XPATH_31) == NULL,
          "names are case-sensitive");

    /* Arities added in later versions */
    check(lookup(FN, "round", 1, XP3_XPATH_20) != NULL, "fn:round#1 in 2.0");
    check(lookup(FN, "round", 2, XP3_XPATH_20) == NULL,
          "no fn:round#2 in 2.0");
    check(lookup(FN, "round", 2, XP3_XPATH_30) != NULL, "fn:round#2 in 3.0");
    check(lookup(FN, "string-join", 1, XP3_XPATH_20) == NULL,
          "no fn:string-join#1 in 2.0");
    check(lookup(FN, "string-join", 1, XP3_XPATH_30) != NULL,
          "fn:string-join#1 in 3.0");
    check(lookup(FN, "tokenize", 1, XP3_XPATH_30) == NULL,
          "no fn:tokenize#1 in 3.0");
    check(lookup(FN, "tokenize", 1, XP3_XPATH_31) != NULL,
          "fn:tokenize#1 in 3.1");

    /* Namespaces added in later versions */
    check(lookup(MATH, "pi", 0, XP3_XPATH_20) == NULL, "no math:pi in 2.0");
    check(lookup(MATH, "pi", 0, XP3_XPATH_30) != NULL, "math:pi in 3.0");
    check(lookup(MAP, "get", 2, XP3_XPATH_30) == NULL, "no map:get in 3.0");
    check(lookup(MAP, "get", 2, XP3_XPATH_31) != NULL, "map:get in 3.1");
    info = lookup(ARRAY, "get", 2, XP3_XPATH_31);
    check((info != NULL) && (info->ns == XP3_FUNC_NS_ARRAY),
          "array:get is not map:get");

    /* fn:concat takes two or more arguments */
    check(lookup(FN, "concat", 1, XP3_XPATH_31) == NULL, "no fn:concat#1");
    info = lookup(FN, "concat", 2, XP3_XPATH_20);
    check((info != NULL) && (info->flags & XP3_FUNC_VARIADIC),
          "fn:concat#2 is variadic");
    check(lookup(FN, "concat", 3, XP3_XPATH_20) == info, "fn:concat#3");
    check(lookup(FN, "concat", INT_MAX, XP3_XPATH_20) == info,
          "fn:concat with INT_MAX arguments");
    check(lookup(FN, "substring", INT_MAX, XP3_XPATH_31) == NULL,
          "fn:substring with INT_MAX arguments");

    /* Not built-in functions */
    check(lookup(BAD_CAST XP3_NS_XS, "integer", 1, XP3_XPATH_31) == NULL,
          "constructor functions are not in the table");
    check(lookup(BAD_CAST "urn:example", "substring", 2, XP3_XPATH_31) ==
          NULL, "other namespace");
    check(lookup(BAD_CAST "", "substring", 2, XP3_XPATH_31) == NULL,
          "no namespace");
    check(lookup(FN, "nosuch", 0, XP3_XPATH_31) == NULL, "unknown name");
    check(lookup(FN, "", 0, XP3_XPATH_31) == NULL, "empty name");
    check(lookup(FN, "true", -1, XP3_XPATH_31) == NULL, "negative arity");
    check(lookup(NULL, "true", 0, XP3_XPATH_31) == NULL, "NULL URI");
    check(lookup(FN, NULL, 0, XP3_XPATH_31) == NULL, "NULL name");
}

static void
testFlags(void) {
    const xp3FuncInfo *info;

    info = lookup(FN, "abs", 1, XP3_XPATH_31);
    check((info != NULL) && (info->flags == 0), "fn:abs has no flags");
    info = lookup(FN, "position", 0, XP3_XPATH_31);
    check((info != NULL) && (info->flags & XP3_FUNC_FOCUS),
          "fn:position is focus-dependent");
    info = lookup(FN, "name", 1, XP3_XPATH_31);
    check((info != NULL) && !(info->flags & XP3_FUNC_FOCUS),
          "fn:name#1 is focus-independent");
    info = lookup(FN, "current-dateTime", 0, XP3_XPATH_31);
    check((info != NULL) && (info->flags & XP3_FUNC_CONTEXT),
          "fn:current-dateTime is context-dependent");
    info = lookup(FN, "error", 0, XP3_XPATH_31);
    check((info != NULL) && (info->flags & XP3_FUNC_NONDETERMINISTIC),
          "fn:error is nondeterministic");
    info = lookup(FN, "sort", 3, XP3_XPATH_31);
    check((info != NULL) && (info->flags & XP3_FUNC_HIGHER_ORDER),
          "fn:sort#3 is higher-order");
    info = lookup(FN, "unordered", 1, XP3_XPATH_31);
    check((info != NULL) && (info->flags == XP3_FUNC_ORDER),
          "fn:unordered is only nondeterministic in its ordering");
    info = lookup(MAP, "keys", 1, XP3_XPATH_31);
    check((info != NULL) && (info->flags == XP3_FUNC_ORDER),
          "map:keys is nondeterministic in its ordering");
    info = lookup(MAP, "for-each", 2, XP3_XPATH_31);
    check((info != NULL) &&
          (info->flags == (XP3_FUNC_ORDER | XP3_FUNC_HIGHER_ORDER)),
          "map:for-each is higher-order and nondeterministic in ordering");
    info = lookup(FN, "distinct-values", 1, XP3_XPATH_31);
    check((info != NULL) &&
          (info->flags == (XP3_FUNC_CONTEXT | XP3_FUNC_ORDER)),
          "fn:distinct-values#1 is context-dependent, order undefined");

    /* Corrections of the function catalog, see codegen/genFunctions.py */
    info = lookup(FN, "boolean", 1, XP3_XPATH_31);
    check((info != NULL) && (info->flags == 0), "fn:boolean has no flags");
    info = lookup(FN, "path", 0, XP3_XPATH_31);
    check((info != NULL) && (info->flags & XP3_FUNC_FOCUS),
          "fn:path#0 is focus-dependent");
    info = lookup(FN, "path", 1, XP3_XPATH_31);
    check((info != NULL) && (info->flags == 0),
          "fn:path#1 is focus-independent");
    info = lookup(ARRAY, "sort", 3, XP3_XPATH_31);
    check((info != NULL) &&
          (info->flags == (XP3_FUNC_CONTEXT | XP3_FUNC_HIGHER_ORDER)),
          "array:sort#3 is context-dependent and higher-order");
    info = lookup(FN, "distinct-values", 2, XP3_XPATH_31);
    check((info != NULL) &&
          (info->flags == (XP3_FUNC_CONTEXT | XP3_FUNC_ORDER)),
          "fn:distinct-values#2 has the same order property as #1");
}

static void
testNames(void) {
    check(xp3FuncNameExists(FN, BAD_CAST "substring", XP3_XPATH_20),
          "fn:substring exists");
    check(!xp3FuncNameExists(FN, BAD_CAST "has-children", XP3_XPATH_20),
          "no fn:has-children in 2.0");
    check(xp3FuncNameExists(FN, BAD_CAST "has-children", XP3_XPATH_30),
          "fn:has-children in 3.0");
    check(!xp3FuncNameExists(FN, BAD_CAST "nosuch", XP3_XPATH_31),
          "unknown name");
    check(!xp3FuncNameExists(MAP, BAD_CAST "substring", XP3_XPATH_31),
          "wrong namespace");
    check(!xp3FuncNameExists(NULL, BAD_CAST "true", XP3_XPATH_31),
          "NULL URI");
    check(!xp3FuncNameExists(FN, NULL, XP3_XPATH_31), "NULL name");

    check(xmlStrEqual(xp3FuncNamespaceUri(XP3_FUNC_NS_MATH), MATH),
          "math namespace");
    check(xp3FuncNamespaceUri((xp3FuncNamespace) 4) == NULL,
          "invalid namespace");
}

/* Whether a type is kind, type and occurrence */
static int
isType(const xp3FuncType *type, xp3AstKind kind, int op,
       xp3Occurrence occurrence) {
    return((type->kind == kind) && (type->type == op) &&
           (type->occurrence == occurrence));
}

/* The parameter and result types, from the signature text */
static void
testTypes(void) {
    const xp3FuncInfo *info;
    size_t i;

    for (i = 0; i < xp3FuncCount(); i++) {
        info = xp3FuncAt(i);
        check((info->arity == 0) == (info->params == NULL),
              info->signature);
    }

    info = lookup(FN, "subsequence", 3, XP3_XPATH_31);
    check((info != NULL) &&
          isType(&info->params[0], XP3_AST_ANY_ITEM_TYPE, 0,
                 XP3_OCC_ZERO_OR_MORE) &&
          isType(&info->params[1], XP3_AST_ATOMIC_TYPE, XP3_TYPE_DOUBLE,
                 XP3_OCC_ONE) &&
          isType(&info->params[2], XP3_AST_ATOMIC_TYPE, XP3_TYPE_DOUBLE,
                 XP3_OCC_ONE) &&
          isType(&info->result, XP3_AST_ANY_ITEM_TYPE, 0,
                 XP3_OCC_ZERO_OR_MORE), "fn:subsequence#3 types");
    info = lookup(FN, "abs", 1, XP3_XPATH_31);
    check((info != NULL) &&
          isType(&info->params[0], XP3_AST_ATOMIC_TYPE, XP3_SCHEMA_NUMERIC,
                 XP3_OCC_OPTIONAL), "fn:abs takes xs:numeric?");
    info = lookup(FN, "one-or-more", 1, XP3_XPATH_31);
    check((info != NULL) &&
          isType(&info->result, XP3_AST_ANY_ITEM_TYPE, 0,
                 XP3_OCC_ONE_OR_MORE), "fn:one-or-more returns item()+");
    info = lookup(FN, "error", 1, XP3_XPATH_31);
    check((info != NULL) && (info->result.kind == XP3_AST_NONE) &&
          isType(&info->params[0], XP3_AST_ATOMIC_TYPE, XP3_TYPE_QNAME,
                 XP3_OCC_OPTIONAL), "fn:error returns none");
    info = lookup(FN, "root", 1, XP3_XPATH_31);
    check((info != NULL) &&
          isType(&info->params[0], XP3_AST_KIND_TEST, XP3_KIND_ANY,
                 XP3_OCC_OPTIONAL), "fn:root takes node()?");
    info = lookup(FN, "analyze-string", 2, XP3_XPATH_31);
    check((info != NULL) &&
          isType(&info->result, XP3_AST_KIND_TEST, XP3_KIND_ELEMENT,
                 XP3_OCC_ONE), "element(fn:analyze-string-result)");
    info = lookup(FN, "sort", 3, XP3_XPATH_31);
    check((info != NULL) &&
          isType(&info->params[2], XP3_AST_FUNCTION_TEST, 0, XP3_OCC_ONE),
          "a typed function test, without the occurrence of its result");
    info = lookup(FN, "function-lookup", 2, XP3_XPATH_31);
    check((info != NULL) &&
          isType(&info->result, XP3_AST_FUNCTION_TEST, 0, XP3_OCC_OPTIONAL),
          "function(*)?");
    info = lookup(MAP, "merge", 1, XP3_XPATH_31);
    check((info != NULL) &&
          isType(&info->params[0], XP3_AST_MAP_TEST, 0,
                 XP3_OCC_ZERO_OR_MORE), "map(*)*");
    info = lookup(ARRAY, "size", 1, XP3_XPATH_31);
    check((info != NULL) &&
          isType(&info->params[0], XP3_AST_ARRAY_TEST, 0, XP3_OCC_ONE),
          "array(*)");
    info = lookup(FN, "concat", 5, XP3_XPATH_31);
    check((info != NULL) && (info->arity == 2) &&
          isType(&info->params[1], XP3_AST_ATOMIC_TYPE, XP3_TYPE_ANY_ATOMIC,
                 XP3_OCC_OPTIONAL), "fn:concat lists two parameters");
}

/*
 * The implemented functions, and the properties constant folding reads
 * from them: the focus functions, those that depend on the default
 * collation and fn:error must not be folded, the others may.
 */
static void
testImplementations(void) {
    static const struct {
        const char *name;
        int arity;
        int flags;
    } implemented[] = {
        { "true", 0, 0 }, { "false", 0, 0 }, { "not", 1, 0 },
        { "boolean", 1, 0 }, { "exists", 1, 0 }, { "empty", 1, 0 },
        { "count", 1, 0 }, { "exactly-one", 1, 0 }, { "zero-or-one", 1, 0 },
        { "one-or-more", 1, 0 }, { "string", 1, 0 }, { "data", 1, 0 },
        { "number", 1, 0 }, { "abs", 1, 0 }, { "ceiling", 1, 0 },
        { "floor", 1, 0 }, { "round", 1, 0 }, { "round", 2, 0 },
        { "round-half-to-even", 1, 0 }, { "round-half-to-even", 2, 0 },
        { "sum", 1, 0 }, { "sum", 2, 0 }, { "avg", 1, 0 },
        { "min", 1, XP3_FUNC_CONTEXT }, { "max", 1, XP3_FUNC_CONTEXT },
        { "min", 2, XP3_FUNC_CONTEXT }, { "max", 2, XP3_FUNC_CONTEXT },
        { "distinct-values", 1, XP3_FUNC_CONTEXT | XP3_FUNC_ORDER },
        { "distinct-values", 2, XP3_FUNC_CONTEXT | XP3_FUNC_ORDER },
        { "index-of", 2, XP3_FUNC_CONTEXT },
        { "index-of", 3, XP3_FUNC_CONTEXT },
        { "deep-equal", 2, XP3_FUNC_CONTEXT },
        { "deep-equal", 3, XP3_FUNC_CONTEXT },
        { "head", 1, 0 }, { "tail", 1, 0 },
        { "reverse", 1, 0 }, { "subsequence", 2, 0 },
        { "subsequence", 3, 0 }, { "remove", 2, 0 },
        { "insert-before", 3, 0 },
        { "codepoints-to-string", 1, 0 }, { "string-to-codepoints", 1, 0 },
        { "codepoint-equal", 2, 0 }, { "concat", 2, XP3_FUNC_VARIADIC },
        { "string-join", 1, 0 }, { "string-join", 2, 0 },
        { "substring", 2, 0 }, { "substring", 3, 0 },
        { "string-length", 1, 0 }, { "normalize-space", 1, 0 },
        { "normalize-unicode", 1, 0 }, { "normalize-unicode", 2, 0 },
        { "upper-case", 1, 0 }, { "lower-case", 1, 0 },
        { "translate", 3, 0 }, { "tokenize", 1, 0 },
        { "matches", 2, 0 }, { "matches", 3, 0 }, { "replace", 3, 0 },
        { "replace", 4, 0 }, { "tokenize", 2, 0 }, { "tokenize", 3, 0 },
        { "analyze-string", 2, XP3_FUNC_NONDETERMINISTIC },
        { "analyze-string", 3, XP3_FUNC_NONDETERMINISTIC },
        { "encode-for-uri", 1, 0 }, { "iri-to-uri", 1, 0 },
        { "escape-html-uri", 1, 0 },
        { "years-from-duration", 1, 0 }, { "months-from-duration", 1, 0 },
        { "days-from-duration", 1, 0 }, { "hours-from-duration", 1, 0 },
        { "minutes-from-duration", 1, 0 },
        { "seconds-from-duration", 1, 0 },
        { "year-from-dateTime", 1, 0 }, { "month-from-dateTime", 1, 0 },
        { "day-from-dateTime", 1, 0 }, { "hours-from-dateTime", 1, 0 },
        { "minutes-from-dateTime", 1, 0 },
        { "seconds-from-dateTime", 1, 0 },
        { "year-from-date", 1, 0 }, { "month-from-date", 1, 0 },
        { "day-from-date", 1, 0 }, { "hours-from-time", 1, 0 },
        { "minutes-from-time", 1, 0 }, { "seconds-from-time", 1, 0 },
        { "timezone-from-dateTime", 1, 0 }, { "timezone-from-date", 1, 0 },
        { "timezone-from-time", 1, 0 }, { "dateTime", 2, 0 },
        { "adjust-dateTime-to-timezone", 2, 0 },
        { "adjust-date-to-timezone", 2, 0 },
        { "adjust-time-to-timezone", 2, 0 },
        { "adjust-dateTime-to-timezone", 1, XP3_FUNC_CONTEXT },
        { "adjust-date-to-timezone", 1, XP3_FUNC_CONTEXT },
        { "adjust-time-to-timezone", 1, XP3_FUNC_CONTEXT },
        { "parse-ietf-date", 1, 0 },
        { "node-name", 1, 0 }, { "name", 1, 0 }, { "local-name", 1, 0 },
        { "namespace-uri", 1, 0 },
        { "root", 1, 0 }, { "has-children", 1, 0 }, { "innermost", 1, 0 },
        { "outermost", 1, 0 }, { "path", 1, 0 }, { "lang", 2, 0 },
        { "in-scope-prefixes", 1, XP3_FUNC_ORDER },
        { "namespace-uri-for-prefix", 2, 0 },
        { "QName", 2, 0 }, { "resolve-QName", 2, 0 },
        { "prefix-from-QName", 1, 0 }, { "local-name-from-QName", 1, 0 },
        { "namespace-uri-from-QName", 1, 0 },
        { "base-uri", 1, 0 }, { "document-uri", 1, 0 },
        { "generate-id", 1, 0 }, { "nilled", 1, 0 },
        { "id", 2, 0 }, { "element-with-id", 2, 0 }, { "idref", 2, 0 },
        { "unordered", 1, XP3_FUNC_ORDER }, { "trace", 1, 0 },
        { "trace", 2, 0 }, { "resolve-uri", 2, 0 },
        { "compare", 2, XP3_FUNC_CONTEXT }, { "compare", 3, XP3_FUNC_CONTEXT },
        { "contains-token", 2, XP3_FUNC_CONTEXT },
        { "contains-token", 3, XP3_FUNC_CONTEXT },
        { "contains", 2, XP3_FUNC_CONTEXT },
        { "contains", 3, XP3_FUNC_CONTEXT },
        { "starts-with", 2, XP3_FUNC_CONTEXT },
        { "starts-with", 3, XP3_FUNC_CONTEXT },
        { "ends-with", 2, XP3_FUNC_CONTEXT },
        { "ends-with", 3, XP3_FUNC_CONTEXT },
        { "substring-before", 2, XP3_FUNC_CONTEXT },
        { "substring-before", 3, XP3_FUNC_CONTEXT },
        { "substring-after", 2, XP3_FUNC_CONTEXT },
        { "substring-after", 3, XP3_FUNC_CONTEXT },
        { "string-length", 0, XP3_FUNC_FOCUS | XP3_FUNC_CONTEXT },
        { "normalize-space", 0, XP3_FUNC_FOCUS | XP3_FUNC_CONTEXT },
        { "string", 0, XP3_FUNC_FOCUS | XP3_FUNC_CONTEXT },
        { "data", 0, XP3_FUNC_FOCUS | XP3_FUNC_CONTEXT },
        { "number", 0, XP3_FUNC_FOCUS | XP3_FUNC_CONTEXT },
        { "node-name", 0, XP3_FUNC_FOCUS | XP3_FUNC_CONTEXT },
        { "name", 0, XP3_FUNC_FOCUS | XP3_FUNC_CONTEXT },
        { "local-name", 0, XP3_FUNC_FOCUS | XP3_FUNC_CONTEXT },
        { "namespace-uri", 0, XP3_FUNC_FOCUS | XP3_FUNC_CONTEXT },
        { "root", 0, XP3_FUNC_FOCUS | XP3_FUNC_CONTEXT },
        { "has-children", 0, XP3_FUNC_FOCUS | XP3_FUNC_CONTEXT },
        { "path", 0, XP3_FUNC_FOCUS | XP3_FUNC_CONTEXT },
        { "lang", 1, XP3_FUNC_FOCUS | XP3_FUNC_CONTEXT },
        { "base-uri", 0, XP3_FUNC_FOCUS | XP3_FUNC_CONTEXT },
        { "document-uri", 0, XP3_FUNC_FOCUS | XP3_FUNC_CONTEXT },
        { "generate-id", 0, XP3_FUNC_FOCUS | XP3_FUNC_CONTEXT },
        { "nilled", 0, XP3_FUNC_FOCUS | XP3_FUNC_CONTEXT },
        { "id", 1, XP3_FUNC_FOCUS | XP3_FUNC_CONTEXT },
        { "element-with-id", 1, XP3_FUNC_FOCUS | XP3_FUNC_CONTEXT },
        { "idref", 1, XP3_FUNC_FOCUS | XP3_FUNC_CONTEXT },
        { "position", 0, XP3_FUNC_FOCUS | XP3_FUNC_CONTEXT },
        { "last", 0, XP3_FUNC_FOCUS | XP3_FUNC_CONTEXT },
        { "default-collation", 0, XP3_FUNC_CONTEXT },
        { "static-base-uri", 0, XP3_FUNC_CONTEXT },
        { "resolve-uri", 1, XP3_FUNC_CONTEXT },
        { "current-dateTime", 0, XP3_FUNC_CONTEXT },
        { "current-date", 0, XP3_FUNC_CONTEXT },
        { "current-time", 0, XP3_FUNC_CONTEXT },
        { "implicit-timezone", 0, XP3_FUNC_CONTEXT },
        /* The default language, calendar and place make all but
         * format-integer#3 context-dependent */
        { "format-integer", 2, XP3_FUNC_CONTEXT },
        { "format-integer", 3, 0 },
        { "format-date", 2, XP3_FUNC_CONTEXT },
        { "format-date", 5, XP3_FUNC_CONTEXT },
        { "format-time", 2, XP3_FUNC_CONTEXT },
        { "format-time", 5, XP3_FUNC_CONTEXT },
        { "format-dateTime", 2, XP3_FUNC_CONTEXT },
        { "format-dateTime", 5, XP3_FUNC_CONTEXT },
        /* Context-dependent with a decimal format name, which the
         * static context resolves (F&O 3.1, 4.7.2) */
        { "format-number", 2, 0 },
        { "format-number", 3, XP3_FUNC_CONTEXT },
        /* Never folded: they ask the resolver of the evaluation */
        { "doc", 1, XP3_FUNC_CONTEXT },
        { "doc-available", 1, XP3_FUNC_CONTEXT },
        { "collection", 0, XP3_FUNC_CONTEXT },
        { "collection", 1, XP3_FUNC_CONTEXT },
        { "uri-collection", 0, XP3_FUNC_CONTEXT },
        { "uri-collection", 1, XP3_FUNC_CONTEXT },
        { "error", 0, XP3_FUNC_NONDETERMINISTIC },
        { "error", 1, XP3_FUNC_NONDETERMINISTIC },
        { "error", 2, XP3_FUNC_NONDETERMINISTIC },
        { "error", 3, XP3_FUNC_NONDETERMINISTIC },
        /* Functions on functions (16.1) */
        { "function-lookup", 2,
          XP3_FUNC_FOCUS | XP3_FUNC_CONTEXT | XP3_FUNC_HIGHER_ORDER },
        { "function-name", 1, XP3_FUNC_HIGHER_ORDER },
        { "function-arity", 1, XP3_FUNC_HIGHER_ORDER },
        /* Higher-order functions (16.2) */
        { "for-each", 2, XP3_FUNC_HIGHER_ORDER },
        { "filter", 2, XP3_FUNC_HIGHER_ORDER },
        { "fold-left", 3, XP3_FUNC_HIGHER_ORDER },
        { "fold-right", 3, XP3_FUNC_HIGHER_ORDER },
        { "for-each-pair", 3, XP3_FUNC_HIGHER_ORDER },
        { "sort", 1, XP3_FUNC_CONTEXT }, { "sort", 2, XP3_FUNC_CONTEXT },
        { "sort", 3, XP3_FUNC_CONTEXT | XP3_FUNC_HIGHER_ORDER },
        { "apply", 2, XP3_FUNC_HIGHER_ORDER },
        /* JSON (17.5) */
        { "parse-json", 1, 0 }, { "parse-json", 2, 0 },
        { "json-doc", 1, XP3_FUNC_CONTEXT },
        { "json-doc", 2, XP3_FUNC_CONTEXT },
        { "json-to-xml", 1, XP3_FUNC_CONTEXT | XP3_FUNC_NONDETERMINISTIC },
        { "json-to-xml", 2, XP3_FUNC_CONTEXT | XP3_FUNC_NONDETERMINISTIC },
        { "xml-to-json", 1, 0 }, { "xml-to-json", 2, 0 },
        /* Parsing (14.7) */
        { "parse-xml", 1, XP3_FUNC_CONTEXT | XP3_FUNC_NONDETERMINISTIC },
        { "parse-xml-fragment", 1,
          XP3_FUNC_CONTEXT | XP3_FUNC_NONDETERMINISTIC },
        /* Text resources and the environment (14.6) */
        { "unparsed-text", 1, XP3_FUNC_CONTEXT },
        { "unparsed-text", 2, XP3_FUNC_CONTEXT },
        { "unparsed-text-lines", 1, XP3_FUNC_CONTEXT },
        { "unparsed-text-lines", 2, XP3_FUNC_CONTEXT },
        { "unparsed-text-available", 1, XP3_FUNC_CONTEXT },
        { "unparsed-text-available", 2, XP3_FUNC_CONTEXT },
        { "environment-variable", 1, XP3_FUNC_CONTEXT },
        { "available-environment-variables", 0, XP3_FUNC_CONTEXT },
        /* random-number-generator (4.9.1), collation-key (5.3.8) and
         * default-language (15.8) */
        { "random-number-generator", 0, XP3_FUNC_HIGHER_ORDER },
        { "random-number-generator", 1, XP3_FUNC_HIGHER_ORDER },
        { "collation-key", 1, XP3_FUNC_CONTEXT },
        { "collation-key", 2, XP3_FUNC_CONTEXT },
        { "default-language", 0, XP3_FUNC_CONTEXT }
    };
    /* All of them may be folded */
    static const struct {
        const char *name;
        int arity;
    } math[] = {
        { "pi", 0 }, { "exp", 1 }, { "exp10", 1 }, { "log", 1 },
        { "log10", 1 }, { "pow", 2 }, { "sqrt", 1 }, { "sin", 1 },
        { "cos", 1 }, { "tan", 1 }, { "asin", 1 }, { "acos", 1 },
        { "atan", 1 }, { "atan2", 2 }
    };
    static const struct {
        const char *name;
        int arity;
        int flags;
    } maps[] = {
        { "merge", 1, 0 }, { "merge", 2, 0 }, { "size", 1, 0 },
        { "keys", 1, XP3_FUNC_ORDER }, { "contains", 2, 0 },
        { "get", 2, 0 }, { "find", 2, 0 }, { "put", 3, 0 },
        { "entry", 2, 0 }, { "remove", 2, 0 },
        { "for-each", 2, XP3_FUNC_HIGHER_ORDER | XP3_FUNC_ORDER }
    };
    static const struct {
        const char *name;
        int arity;
        int flags;
    } arrays[] = {
        { "size", 1, 0 }, { "get", 2, 0 }, { "put", 3, 0 },
        { "append", 2, 0 }, { "subarray", 2, 0 }, { "subarray", 3, 0 },
        { "remove", 2, 0 }, { "insert-before", 3, 0 }, { "head", 1, 0 },
        { "tail", 1, 0 }, { "reverse", 1, 0 }, { "join", 1, 0 },
        { "for-each", 2, XP3_FUNC_HIGHER_ORDER },
        { "filter", 2, XP3_FUNC_HIGHER_ORDER },
        { "fold-left", 3, XP3_FUNC_HIGHER_ORDER },
        { "fold-right", 3, XP3_FUNC_HIGHER_ORDER },
        { "for-each-pair", 3, XP3_FUNC_HIGHER_ORDER },
        { "sort", 1, XP3_FUNC_CONTEXT }, { "sort", 2, XP3_FUNC_CONTEXT },
        { "sort", 3, XP3_FUNC_CONTEXT | XP3_FUNC_HIGHER_ORDER },
        { "flatten", 1, 0 }
    };
    size_t count = 0;
    size_t i;

    for (i = 0; i < sizeof(implemented) / sizeof(implemented[0]); i++) {
        const xp3FuncInfo *info = lookup(FN, implemented[i].name,
                                         implemented[i].arity,
                                         XP3_XPATH_31);
        char what[200];

        snprintf(what, sizeof(what), "fn:%s#%d implemented, flags %d",
                 implemented[i].name, implemented[i].arity,
                 implemented[i].flags);
        check((info != NULL) && (xp3FuncImplementation(info) != NULL) &&
              (info->flags == implemented[i].flags), what);
    }
    for (i = 0; i < sizeof(math) / sizeof(math[0]); i++) {
        const xp3FuncInfo *info = lookup(MATH, math[i].name, math[i].arity,
                                         XP3_XPATH_30);
        char what[200];

        snprintf(what, sizeof(what), "math:%s#%d implemented", math[i].name,
                 math[i].arity);
        check((info != NULL) && (xp3FuncImplementation(info) != NULL) &&
              (info->flags == 0), what);
    }
    for (i = 0; i < sizeof(maps) / sizeof(maps[0]); i++) {
        const xp3FuncInfo *info = lookup(MAP, maps[i].name, maps[i].arity,
                                         XP3_XPATH_31);
        char what[200];

        snprintf(what, sizeof(what), "map:%s#%d implemented", maps[i].name,
                 maps[i].arity);
        check((info != NULL) && (xp3FuncImplementation(info) != NULL) &&
              (info->flags == maps[i].flags), what);
    }
    for (i = 0; i < sizeof(arrays) / sizeof(arrays[0]); i++) {
        const xp3FuncInfo *info = lookup(ARRAY, arrays[i].name,
                                         arrays[i].arity, XP3_XPATH_31);
        char what[200];

        snprintf(what, sizeof(what), "array:%s#%d implemented",
                 arrays[i].name, arrays[i].arity);
        check((info != NULL) && (xp3FuncImplementation(info) != NULL) &&
              (info->flags == arrays[i].flags), what);
    }
    for (i = 0; i < xp3FuncCount(); i++) {
        if (xp3FuncImplementation(xp3FuncAt(i)) != NULL)
            count++;
    }
    check(count == sizeof(implemented) / sizeof(implemented[0]) +
                   sizeof(math) / sizeof(math[0]) +
                   sizeof(maps) / sizeof(maps[0]) +
                   sizeof(arrays) / sizeof(arrays[0]),
          "no other function implemented");
    check(xp3FuncImplementation(lookup(FN, "serialize", 1,
                                       XP3_XPATH_31)) == NULL,
          "fn:serialize#1 is not implemented yet");
}

int
main(void) {
    xmlInitParser();

    XP3_TEST_RUN(testTable);
    XP3_TEST_RUN(testLookup);
    XP3_TEST_RUN(testFlags);
    XP3_TEST_RUN(testNames);
    XP3_TEST_RUN(testTypes);
    XP3_TEST_RUN(testImplementations);

    return(xp3TestDone());
}
