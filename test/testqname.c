/*
 * testqname.c: tests for QNames: the cast to xs:QName, the QName
 * functions, and QNames in comparisons and sequence functions
 *
 * Expressions are compiled with a static context that binds p and q
 * to the same URI and r to another, and evaluated on a document whose
 * own bindings differ, so that a cast shows which ones it used.
 * Results are compared as "type:string value" for each item, or
 * "error:CODE". Every case is evaluated optimized and without
 * optimizing, so a folded cast must give what the evaluation gives.
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <libxml/parser.h>
#include <libxml/tree.h>
#include <libxml/xmlmemory.h>

#include <libxpath3/xpath3.h>
#include "private/xp3ast.h"
#include "private/xp3context.h"
#include "private/xp3static.h"
#include "testalloc.h"
#include "testtap.h"

#define NS_P "urn:p"
#define NS_R "urn:r"
#define NS_DEFAULT "urn:default-element"

/* The document: its prefix p is not the static context's */
static const char xp3QNameDoc[] =
    "<root xmlns:p='urn:document'>"
    "<s xmlns:eg='urn:eg'/>"
    "<d xmlns='urn:d' xmlns:eg='urn:eg'>"
    "<u xmlns=''><v xmlns:eg='urn:eg2'/></u></d>"
    "<item name='p:a'/><item name=' q:a&#9;'/><item name='x:a'/>"
    "<item name='plain'/><item name='1bad'/>"
    "</root>";

static xmlDocPtr qnameDoc;

static void
check(int cond, const char *what) {
    xp3TestCheck(cond, what);
}

/*
 * Evaluating
 */

/* Append an item's description to out, after a space unless first */
static void
appendItem(char *out, size_t size, const char *item) {
    size_t used = strlen(out);

    if (used > 0)
        snprintf(out + used, size - used, " %s", item);
    else
        snprintf(out, size, "%s", item);
}

/* A result as "type:value" for each item, separated by spaces */
static void
describe(const xp3Sequence *seq, char *out, size_t size) {
    size_t i;

    out[0] = 0;
    for (i = 0; i < xp3SequenceLength(seq); i++) {
        int type = xp3SequenceAtomicType(seq, i);
        xmlChar *value = xp3SequenceStringValue(seq, i);
        char item[512];

        if (value == NULL) {
            snprintf(out, size, "error:NO_MEMORY");
            return;
        }
        if (type < 0)
            snprintf(item, sizeof(item), "node:%s", (const char *) value);
        else
            snprintf(item, sizeof(item), "%s:%s",
                     (const char *) xp3AtomicTypeName(
                         (xp3AtomicType) type),
                     (const char *) value);
        xmlFree(value);
        appendItem(out, size, item);
    }
}

/* Compile and evaluate on the document, and describe the result or the
 * error */
static void
run(const xp3StaticContext *sctx, const char *expr, char *out,
    size_t size) {
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3Error *err = NULL;
    xp3Expr *compiled = NULL;
    xp3Sequence *result = NULL;

    if ((ctx == NULL) ||
        (xp3SetContextNode(ctx, xmlDocGetRootElement(qnameDoc)) < 0)) {
        snprintf(out, size, "error:NO_MEMORY");
        xp3FreeDynamicContext(ctx);
        return;
    }
    compiled = xp3Compile(sctx, BAD_CAST expr, &err);
    if (compiled != NULL)
        result = xp3Evaluate(compiled, ctx, &err);
    if (result != NULL)
        describe(result, out, size);
    else
        snprintf(out, size, "error:%s", (const char *) xp3ErrorCode(err));
    xp3FreeSequence(result);
    xp3FreeExpr(compiled);
    xp3ErrorFree(err);
    xp3FreeDynamicContext(ctx);
}

/* Evaluate optimized and without optimizing, and compare both with the
 * expected result */
static void
checkEval(xp3StaticContext *sctx, const char *expr, const char *expected) {
    char actual[1024];
    char plain[1024];

    run(sctx, expr, actual, sizeof(actual));
    sctx->noOptimize = 1;
    run(sctx, expr, plain, sizeof(plain));
    sctx->noOptimize = 0;
    if (strcmp(actual, expected) != 0)
        xp3TestFail("%s\n  expected: %s\n  actual:   %s", expr, expected,
                    actual);
    else if (strcmp(plain, expected) != 0)
        xp3TestFail("%s without optimizing\n  expected: %s\n  actual:   %s",
                    expr, expected, plain);
}

typedef struct {
    const char *expr;
    const char *expected;
} xp3EvalCase;

/* A static context at a level, with p and q bound to one URI and r to
 * another, and a default element namespace if one is given */
static xp3StaticContext *
newContext(xp3LanguageLevel level, const char *defaultNs) {
    xp3StaticContext *sctx = xp3NewStaticContext();

    if ((sctx == NULL) ||
        (xp3SetStaticContextLanguageLevel(sctx, level) < 0) ||
        (xp3DeclareNamespace(sctx, BAD_CAST "p", BAD_CAST NS_P) < 0) ||
        (xp3DeclareNamespace(sctx, BAD_CAST "q", BAD_CAST NS_P) < 0) ||
        (xp3DeclareNamespace(sctx, BAD_CAST "r", BAD_CAST NS_R) < 0) ||
        (xp3SetDefaultElementNamespace(sctx, BAD_CAST defaultNs) < 0)) {
        xp3FreeStaticContext(sctx);
        return(NULL);
    }
    return(sctx);
}

static void
checkCases(xp3LanguageLevel level, const char *defaultNs,
           const xp3EvalCase *cases, size_t count) {
    xp3StaticContext *sctx = newContext(level, defaultNs);
    size_t i;

    if (sctx == NULL) {
        check(0, "static context created");
        return;
    }
    for (i = 0; i < count; i++)
        checkEval(sctx, cases[i].expr, cases[i].expected);
    xp3FreeStaticContext(sctx);
}

#define CHECK_CASES(level, defaultNs, cases) \
    checkCases(level, defaultNs, cases, sizeof(cases) / sizeof((cases)[0]))

/*
 * The cast to xs:QName (F&O 3.1, 18.2 and 19.2)
 */

static const xp3EvalCase castCases[] = {
    /* The value keeps its prefix */
    { "xs:QName('p:a')", "QName:p:a" },
    { "'p:a' cast as xs:QName", "QName:p:a" },
    { "namespace-uri-from-QName(xs:QName('p:a'))", "anyURI:" NS_P },
    { "namespace-uri-from-QName(xs:QName('r:a'))", "anyURI:" NS_R },
    { "local-name-from-QName('q:a' cast as xs:QName)", "NCName:a" },
    { "prefix-from-QName(xs:QName('q:a'))", "NCName:q" },
    /* Whitespace is collapsed first */
    { "xs:QName('  p:a\t\n')", "QName:p:a" },
    { "xs:QName(' plain ')", "QName:plain" },
    /* Without a prefix and without a default element namespace: none */
    { "namespace-uri-from-QName(xs:QName('plain'))", "anyURI:" },
    /* From untyped values and string subtypes */
    { "xs:untypedAtomic('p:a') cast as xs:QName", "QName:p:a" },
    { "xs:QName(xs:NCName('plain'))", "QName:plain" },
    { "xs:QName(xs:token('r:t'))", "QName:r:t" },
    /* From a QName: the same value */
    { "xs:QName(QName('urn:x', 'y:z'))", "QName:y:z" },
    { "namespace-uri-from-QName(xs:QName(QName('urn:x', 'y:z')))",
      "anyURI:urn:x" },
    { "() cast as xs:QName?", "" },
    { "empty(xs:QName(()))", "boolean:true" },
    /* castable */
    { "'p:a' castable as xs:QName", "boolean:true" },
    { "'x:a' castable as xs:QName", "boolean:false" },
    { "'1a' castable as xs:QName", "boolean:false" },
    { "'' castable as xs:QName", "boolean:false" },
    { "3 castable as xs:QName", "boolean:false" },
    { "xs:QName('p:a') castable as xs:QName", "boolean:true" },
    { "() castable as xs:QName", "boolean:false" },
    { "() castable as xs:QName?", "boolean:true" },
    /* Invalid lexical forms */
    { "xs:QName('')", "error:FORG0001" },
    { "xs:QName('   ')", "error:FORG0001" },
    { "xs:QName('1a')", "error:FORG0001" },
    { "xs:QName(':a')", "error:FORG0001" },
    { "xs:QName('p:')", "error:FORG0001" },
    { "xs:QName('p:a:b')", "error:FORG0001" },
    { "xs:QName('p :a')", "error:FORG0001" },
    { "xs:QName('a b')", "error:FORG0001" },
    { "xs:QName('p:1a')", "error:FORG0001" },
    /* Unbound prefixes, also the document's and xmlns */
    { "xs:QName('x:a')", "error:FONS0004" },
    { "xs:QName('xmlns:a')", "error:FONS0004" },
    { "xs:QName(string(item[3]/@name))", "error:FONS0004" },
    /* Other types can't be cast */
    { "3 cast as xs:QName", "error:XPTY0004" },
    { "xs:anyURI('p:a') cast as xs:QName", "error:XPTY0004" },
    { "() cast as xs:QName", "error:XPTY0004" },
    { "('p:a', 'q:a') cast as xs:QName", "error:XPTY0004" },
    /* The string value of a QName, with and without a prefix */
    { "string(xs:QName('p:a'))", "string:p:a" },
    { "string(QName('urn:x', 'local'))", "string:local" },
    { "xs:QName('r:t') cast as xs:untypedAtomic", "untypedAtomic:r:t" },
    { "xs:QName('plain') cast as xs:string", "string:plain" }
};

static void
testCast(void) {
    CHECK_CASES(XP3_XPATH_31, NULL, castCases);
}

/* Unprefixed names are in the default element/type namespace (F&O 3.1,
 * 18.2); prefixed ones are not */
static const xp3EvalCase defaultNsCases[] = {
    { "namespace-uri-from-QName(xs:QName('plain'))", "anyURI:" NS_DEFAULT },
    { "namespace-uri-from-QName(xs:QName(*:item[4]/@name))",
      "anyURI:" NS_DEFAULT },
    { "namespace-uri-from-QName(xs:QName('p:a'))", "anyURI:" NS_P },
    { "prefix-from-QName(xs:QName('plain'))", "" },
    { "xs:QName('plain') eq QName('" NS_DEFAULT "', 'plain')",
      "boolean:true" }
};

static void
testDefaultElementNamespace(void) {
    CHECK_CASES(XP3_XPATH_31, NS_DEFAULT, defaultNsCases);
}

/* The prefixes every static context binds */
static const xp3EvalCase predeclaredCases[] = {
    { "namespace-uri-from-QName(xs:QName('xml:lang'))",
      "anyURI:http://www.w3.org/XML/1998/namespace" },
    { "namespace-uri-from-QName(xs:QName('xs:integer'))",
      "anyURI:http://www.w3.org/2001/XMLSchema" },
    { "namespace-uri-from-QName(xs:QName('xsi:type'))",
      "anyURI:http://www.w3.org/2001/XMLSchema-instance" },
    { "namespace-uri-from-QName(xs:QName('fn:count'))",
      "anyURI:http://www.w3.org/2005/xpath-functions" },
    { "namespace-uri-from-QName(xs:QName('math:pi'))",
      "anyURI:http://www.w3.org/2005/xpath-functions/math" },
    { "namespace-uri-from-QName(xs:QName('map:get'))",
      "anyURI:http://www.w3.org/2005/xpath-functions/map" },
    { "namespace-uri-from-QName(xs:QName('array:get'))",
      "anyURI:http://www.w3.org/2005/xpath-functions/array" },
    { "namespace-uri-from-QName(xs:QName('err:FORG0001'))",
      "anyURI:http://www.w3.org/2005/xqt-errors" }
};

static void
testPredeclaredPrefixes(void) {
    char actual[256];
    size_t i;

    CHECK_CASES(XP3_XPATH_31, NULL, predeclaredCases);
    /* Without a static context, the same prefixes */
    for (i = 0; i < sizeof(predeclaredCases) / sizeof(predeclaredCases[0]);
         i++) {
        run(NULL, predeclaredCases[i].expr, actual, sizeof(actual));
        if (strcmp(actual, predeclaredCases[i].expected) != 0)
            xp3TestFail("%s without a static context gave %s",
                        predeclaredCases[i].expr, actual);
    }
    run(NULL, "xs:QName('p:a')", actual, sizeof(actual));
    check(strcmp(actual, "error:FONS0004") == 0,
          "p is not bound without a static context");
}

/*
 * Language levels: XPath 2.0 casts only a string literal to xs:QName
 * (XPath 2.0, 3.10.2 and 3.10.3); 3.0 and 3.1 cast any string or
 * untyped value
 */

static const xp3EvalCase level20Cases[] = {
    { "xs:QName('p:a')", "QName:p:a" },
    { "'q:a' cast as xs:QName", "QName:q:a" },
    { "'p:a' castable as xs:QName", "boolean:true" },
    { "xs:QName('x:a')", "error:FONS0004" },
    { "xs:QName('1a')", "error:FORG0001" },
    /* Not a literal: a type error, and not castable */
    { "for $s in 'p:a' return $s cast as xs:QName", "error:XPTY0004" },
    { "for $s in 'p:a' return $s castable as xs:QName", "boolean:false" },
    { "xs:QName(concat('p:', 'a'))", "error:XPTY0004" },
    { "xs:QName(string(item[1]/@name))", "error:XPTY0004" },
    { "xs:untypedAtomic('p:a') cast as xs:QName", "error:XPTY0004" },
    { "xs:QName(item[1]/@name)", "error:XPTY0004" },
    /* A QName is cast from any expression */
    { "for $n in QName('urn:x', 'y:z') return xs:QName($n)", "QName:y:z" },
    /* Untyped values for a QName parameter, and compared with one */
    { "local-name-from-QName(item[1]/@name)", "error:XPTY0004" },
    { "item[1]/@name = xs:QName('p:a')", "error:XPTY0004" }
};

/* The run-time path at 3.0 and 3.1, with the static context's p, not
 * the document's */
static const xp3EvalCase level30Cases[] = {
    { "xs:QName(string(item[1]/@name))", "QName:p:a" },
    { "namespace-uri-from-QName(xs:QName(string(item[1]/@name)))",
      "anyURI:" NS_P },
    { "xs:QName(item[2]/@name)", "QName:q:a" },
    { "for $i in item return $i/@name castable as xs:QName",
      "boolean:true boolean:true boolean:false boolean:true boolean:false" },
    { "for $s in 'p:a' return $s cast as xs:QName", "QName:p:a" },
    { "xs:QName(concat('r:', 'b'))", "QName:r:b" },
    { "xs:QName(string(item[3]/@name))", "error:FONS0004" },
    { "xs:QName(string(item[5]/@name))", "error:FORG0001" },
    { "local-name-from-QName(item[1]/@name)", "error:XPTY0117" },
    { "item[1]/@name = xs:QName('q:a')", "boolean:true" },
    { "item[1]/@name = xs:QName('r:a')", "boolean:false" },
    { "item[3]/@name = xs:QName('p:a')", "error:FONS0004" },
    { "item[5]/@name = xs:QName('p:a')", "error:FORG0001" }
};

static void
testLevels(void) {
    CHECK_CASES(XP3_XPATH_20, NULL, level20Cases);
    CHECK_CASES(XP3_XPATH_30, NULL, level30Cases);
    CHECK_CASES(XP3_XPATH_31, NULL, level30Cases);
}

/*
 * Folding and the namespaces the compiled expression keeps
 */

/* Whether an expression compiles to a constant, -1 if it doesn't
 * compile */
static int
isFolded(const xp3StaticContext *sctx, const char *expr) {
    xp3Expr *compiled = xp3Compile(sctx, BAD_CAST expr, NULL);
    int folded;

    if (compiled == NULL) {
        xp3TestFail("%s doesn't compile", expr);
        return(-1);
    }
    folded = (compiled->ast->root->kind == XP3_AST_CONSTANT);
    xp3FreeExpr(compiled);
    return(folded);
}

/* Whether the compiled expression keeps the namespaces, -1 if it
 * doesn't compile */
static int
keepsNamespaces(const xp3StaticContext *sctx, const char *expr) {
    xp3Expr *compiled = xp3Compile(sctx, BAD_CAST expr, NULL);
    int keeps;

    if (compiled == NULL) {
        xp3TestFail("%s doesn't compile", expr);
        return(-1);
    }
    keeps = (compiled->namespaces != NULL);
    xp3FreeExpr(compiled);
    return(keeps);
}

static void
testFolding(void) {
    xp3StaticContext *sctx = newContext(XP3_XPATH_31, NULL);
    xp3StaticContext *sctx20 = newContext(XP3_XPATH_20, NULL);

    if ((sctx == NULL) || (sctx20 == NULL)) {
        check(0, "static contexts created");
        goto done;
    }
    check(isFolded(sctx, "xs:QName('p:a')") == 1,
          "a cast of a literal is folded");
    check(isFolded(sctx, "namespace-uri-from-QName(xs:QName('p:a'))") == 1,
          "and so are the functions on it");
    check(isFolded(sctx, "QName('urn:x', 'p:a') eq QName('urn:x', 'q:a')") ==
          1, "and comparisons of QNames");
    check(isFolded(sctx20, "xs:QName('p:a')") == 1,
          "a cast of a literal is folded at 2.0");
    check(isFolded(sctx, "xs:QName('x:a')") == 0,
          "an unbound prefix is left for the evaluation");
    check(isFolded(sctx, "xs:QName('1a')") == 0,
          "and so is an invalid lexical form");
    check(isFolded(sctx20, "for $s in 'p:a' return xs:QName($s)") == 0,
          "and so is a cast that 2.0 doesn't allow");
    check(isFolded(sctx, "xs:QName(string(item[1]/@name))") == 0,
          "a cast of a node's value is evaluated");

    check(keepsNamespaces(sctx, "1 + 1") == 0,
          "an expression without a cast to xs:QName keeps no namespaces");
    check(keepsNamespaces(sctx, "xs:integer('1')") == 0,
          "nor does one with another cast");
    check(keepsNamespaces(sctx, "xs:QName(string(item[1]/@name))") == 1,
          "a constructor call to xs:QName keeps them");
    check(keepsNamespaces(sctx, "'p:a' castable as xs:QName") == 1,
          "so does castable");
    check(keepsNamespaces(sctx, "@name = 'a'") == 1,
          "and a general comparison, which may cast an untyped value");

done:
    xp3FreeStaticContext(sctx);
    xp3FreeStaticContext(sctx20);
}

/* The compiled expression keeps a copy of the namespaces: evaluating
 * it after the static context is freed resolves the same prefixes */
static void
testFreedStaticContext(void) {
    xp3StaticContext *sctx = newContext(XP3_XPATH_31, NS_DEFAULT);
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3Expr *compiled = NULL;
    xp3Sequence *result = NULL;
    char actual[512];

    if ((sctx == NULL) || (ctx == NULL) ||
        (xp3SetContextNode(ctx, xmlDocGetRootElement(qnameDoc)) < 0)) {
        check(0, "contexts created");
        goto done;
    }
    compiled = xp3Compile(sctx, BAD_CAST
                          "(for $i in *:item[position() = (1, 2, 4)] return "
                          "string(namespace-uri-from-QName("
                          "xs:QName(string($i/@name)))), "
                          "xs:QName('r:t') eq QName('" NS_R "', 'x:t'))",
                          NULL);
    xp3FreeStaticContext(sctx);
    sctx = NULL;
    if (compiled == NULL) {
        check(0, "expression compiled");
        goto done;
    }
    result = xp3Evaluate(compiled, ctx, NULL);
    if (result == NULL) {
        check(0, "evaluated after freeing the static context");
        goto done;
    }
    describe(result, actual, sizeof(actual));
    if (strcmp(actual, "string:" NS_P " string:" NS_P " string:" NS_DEFAULT
               " boolean:true") != 0)
        xp3TestFail("after freeing the static context: %s", actual);

done:
    xp3FreeSequence(result);
    xp3FreeExpr(compiled);
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(sctx);
}

/* xs:NOTATION stays a static error (XPath 3.1, 3.14.2 and 3.14.3) */
static const xp3EvalCase notationCases[] = {
    { "'a' cast as xs:NOTATION", "error:XPST0080" },
    { "'p:a' castable as xs:NOTATION", "error:XPST0080" },
    { "() cast as xs:NOTATION?", "error:XPST0080" },
    { "xs:NOTATION('p:a')", "error:XPST0017" },
    { "xs:QName('p:a') instance of xs:NOTATION", "boolean:false" }
};

static void
testNotation(void) {
    CHECK_CASES(XP3_XPATH_20, NULL, notationCases);
    CHECK_CASES(XP3_XPATH_31, NULL, notationCases);
}

/*
 * The QName functions (F&O 3.1, 10.1 and 10.2), with the examples of
 * the spec
 */

static const xp3EvalCase functionCases[] = {
    /* fn:QName, 10.1.2 */
    { "QName('http://www.example.com/example', 'person')",
      "QName:person" },
    { "namespace-uri-from-QName("
      "QName('http://www.example.com/example', 'person'))",
      "anyURI:http://www.example.com/example" },
    { "prefix-from-QName(QName('http://www.example.com/example', 'person'))",
      "" },
    { "QName('http://www.example.com/example', 'ht:person')",
      "QName:ht:person" },
    { "prefix-from-QName("
      "QName('http://www.example.com/example', 'ht:person'))", "NCName:ht" },
    { "local-name-from-QName("
      "QName('http://www.example.com/example', 'ht:person'))",
      "NCName:person" },
    { "QName('', 'person') eq QName((), 'person')", "boolean:true" },
    { "namespace-uri-from-QName(QName((), 'person'))", "anyURI:" },
    { "QName(' urn:x ', '\tp:a ')", "QName:p:a" },
    { "namespace-uri-from-QName(QName(' urn:x ', 'p:a'))", "anyURI:urn:x" },
    { "QName('', 'p:a')", "error:FOCA0002" },
    { "QName((), 'p:a')", "error:FOCA0002" },
    { "QName(' ', 'p:a')", "error:FOCA0002" },
    { "QName('urn:x', '')", "error:FOCA0002" },
    { "QName('urn:x', '1a')", "error:FOCA0002" },
    { "QName('urn:x', 'p:a:b')", "error:FOCA0002" },
    { "QName('urn:x', ':a')", "error:FOCA0002" },
    { "QName('urn:x', 'a:')", "error:FOCA0002" },
    { "QName('urn:x', 1)", "error:XPTY0004" },
    /* A prefix need not be bound anywhere */
    { "QName('urn:x', 'nowhere:a')", "QName:nowhere:a" },

    /* fn:resolve-QName, 10.1.1: the example's element has one binding,
     * eg */
    { "namespace-uri-from-QName(resolve-QName('hello', s))", "anyURI:" },
    { "namespace-uri-from-QName(resolve-QName('eg:myFunc', s))",
      "anyURI:urn:eg" },
    { "local-name-from-QName(resolve-QName('eg:myFunc', s))",
      "NCName:myFunc" },
    { "resolve-QName('eg:myFunc', s)", "QName:eg:myFunc" },
    /* The default namespace applies, xmlns='' takes it away, and the
     * nearest declaration of a prefix wins */
    { "namespace-uri-from-QName(resolve-QName('hello', *:d))",
      "anyURI:urn:d" },
    { "namespace-uri-from-QName(resolve-QName('hello', *:d/u))",
      "anyURI:" },
    { "namespace-uri-from-QName(resolve-QName('eg:x', *:d/u/v))",
      "anyURI:urn:eg2" },
    { "namespace-uri-from-QName(resolve-QName('xml:lang', .))",
      "anyURI:http://www.w3.org/XML/1998/namespace" },
    /* The document's p, not the static context's */
    { "namespace-uri-from-QName(resolve-QName('p:a', .))",
      "anyURI:urn:document" },
    { "resolve-QName(' eg:x\n', s)", "QName:eg:x" },
    { "resolve-QName((), s)", "" },
    { "resolve-QName('r:a', s)", "error:FONS0004" },
    { "resolve-QName('xmlns:a', s)", "error:FONS0004" },
    { "resolve-QName('1a', s)", "error:FOCA0002" },
    { "resolve-QName('', s)", "error:FOCA0002" },
    { "resolve-QName('a', item[1]/@name)", "error:XPTY0004" },
    { "resolve-QName('a', ())", "error:XPTY0004" },

    /* The parts, 10.2.2 to 10.2.4 */
    { "local-name-from-QName(QName('http://www.example.com/example', "
      "'person'))", "NCName:person" },
    { "namespace-uri-from-QName(QName('http://www.example.com/example', "
      "'person'))", "anyURI:http://www.example.com/example" },
    { "prefix-from-QName(())", "" },
    { "local-name-from-QName(())", "" },
    { "namespace-uri-from-QName(())", "" },
    { "prefix-from-QName(QName('urn:x', 'local'))", "" },
    { "prefix-from-QName(QName('urn:x', 'p:local')) instance of xs:NCName",
      "boolean:true" },
    { "namespace-uri-from-QName(QName('', 'local')) instance of xs:anyURI",
      "boolean:true" },
    { "prefix-from-QName('p:a')", "error:XPTY0004" },

    /* The node functions that make or read QNames */
    { "prefix-from-QName(node-name(item[1]/@name))", "" },
    { "namespace-uri-from-QName(node-name(*:d))", "anyURI:urn:d" },
    { "namespace-uri-for-prefix('eg', *:d/u/v)", "anyURI:urn:eg2" },
    { "namespace-uri-for-prefix('', *:d/u)", "" },
    { "count(in-scope-prefixes(*:d/u/v))", "integer:3" }
};

static void
testFunctions(void) {
    CHECK_CASES(XP3_XPATH_31, NULL, functionCases);
    CHECK_CASES(XP3_XPATH_20, NULL, functionCases);
}

/*
 * QNames in comparisons and sequence functions: equal if their URIs
 * and local names are (op:QName-equal, F&O 3.1, 10.2.1), whatever
 * their prefixes, and without order
 */

static const xp3EvalCase compareCases[] = {
    { "QName('urn:x', 'a:l') eq QName('urn:x', 'b:l')", "boolean:true" },
    { "xs:QName('p:a') eq xs:QName('q:a')", "boolean:true" },
    { "xs:QName('p:a') ne xs:QName('q:a')", "boolean:false" },
    { "xs:QName('p:a') eq xs:QName('r:a')", "boolean:false" },
    { "QName('urn:x', 'l') eq QName('', 'l')", "boolean:false" },
    { "QName('urn:x', 'l') eq QName('urn:x', 'L')", "boolean:false" },
    { "QName('', 'l') eq QName((), 'l')", "boolean:true" },
    { "xs:QName('p:a') lt xs:QName('q:a')", "error:XPTY0004" },
    { "xs:QName('p:a') ge xs:QName('q:a')", "error:XPTY0004" },
    { "xs:QName('p:a') eq 'p:a'", "error:XPTY0004" },
    { "xs:QName('p:a') = (xs:QName('r:a'), xs:QName('q:a'))",
      "boolean:true" },
    { "xs:QName('p:a') != xs:QName('q:a')", "boolean:false" },
    { "xs:QName('p:a') < xs:QName('q:a')", "error:XPTY0004" },
    { "xs:untypedAtomic('q:a') = xs:QName('p:a')", "boolean:true" },
    { "xs:QName('p:a') != xs:untypedAtomic('r:a')", "boolean:true" },
    { "count(distinct-values((QName('urn:x', 'a:l'), "
      "QName('urn:x', 'b:l'), QName('urn:y', 'l'))))", "integer:2" },
    { "distinct-values((QName('urn:x', 'a:l'), QName('urn:x', 'b:l')))",
      "QName:a:l" },
    { "index-of((QName('urn:x', 'a:l'), QName('urn:y', 'l'), "
      "QName('urn:x', 'b:l')), QName('urn:x', 'l'))",
      "integer:1 integer:3" },
    { "index-of((xs:QName('p:a'), 'p:a'), xs:QName('q:a'))", "integer:1" },
    { "deep-equal(QName('urn:x', 'a:l'), QName('urn:x', 'b:l'))",
      "boolean:true" },
    { "deep-equal((xs:QName('p:a'), 1), (xs:QName('q:a'), 1))",
      "boolean:true" },
    { "deep-equal(xs:QName('p:a'), xs:QName('r:a'))", "boolean:false" },
    { "deep-equal(xs:QName('p:a'), 'p:a')", "boolean:false" },
    { "min((xs:QName('p:a'), xs:QName('p:b')))", "error:FORG0006" },
    { "max(xs:QName('p:a'))", "error:FORG0006" },
    { "boolean(xs:QName('p:a'))", "error:FORG0006" }
};

static void
testComparisons(void) {
    CHECK_CASES(XP3_XPATH_31, NULL, compareCases);
}

/*
 * Random properties: for random URIs, prefixes and local names,
 * QName($uri, $lexical) gives back its parts through the accessors,
 * and equality ignores the prefix but not the URI
 */

/* xorshift64, for repeatable random tests */
static uint64_t rngState = UINT64_C(0x9E3779B97F4A7C15);

static uint64_t
rng(void) {
    rngState ^= rngState << 13;
    rngState ^= rngState >> 7;
    rngState ^= rngState << 17;
    return(rngState);
}

/* A random number from 0 to limit - 1 */
static size_t
randomBelow(size_t limit) {
    return((size_t) (rng() % limit));
}

/* Append one character, chosen from a set of ASCII ones and a two-byte
 * letter, to a buffer of at least 3 free bytes */
static void
appendRandomChar(char *out, size_t *len, const char *ascii) {
    if (randomBelow(8) == 0) {
        /* U+00E9, a name start character */
        out[(*len)++] = (char) 0xC3;
        out[(*len)++] = (char) 0xA9;
        return;
    }
    out[(*len)++] = ascii[randomBelow(strlen(ascii))];
}

/* A random NCName of 1 to 8 characters */
static void
randomNCName(char *out, size_t size) {
    size_t count = 1 + randomBelow(8);
    size_t len = 0;
    size_t i;

    (void) size;
    appendRandomChar(out, &len, "abcxyzABCXYZ_");
    for (i = 1; i < count; i++)
        appendRandomChar(out, &len, "abcxyzABCXYZ_019-.");
    out[len] = 0;
}

/* A random URI, sometimes the empty one */
static void
randomUri(char *out, size_t size) {
    size_t count = randomBelow(12);
    size_t len;
    size_t i;

    (void) size;
    out[0] = 0;
    if (randomBelow(6) == 0)
        return;
    strcpy(out, "urn:");
    len = strlen(out);
    for (i = 0; i < count; i++)
        appendRandomChar(out, &len, "abcxyz019/:#.-");
    out[len] = 0;
}

/* Bind a string to a variable */
static int
bindString(xp3DynamicContext *ctx, const char *name, const char *value) {
    const xmlChar *strs[1];
    xp3Sequence *seq;
    int ret;

    strs[0] = BAD_CAST value;
    seq = xp3NewStringSequence(strs, 1);
    if (seq == NULL)
        return(-1);
    ret = xp3BindVariable(ctx, NULL, BAD_CAST name, seq);
    xp3FreeSequence(seq);
    return(ret);
}

/* One random QName through the compiled property expression; returns
 * 0 if it holds */
static int
checkRandomQName(const xp3Expr *compiled) {
    char uri[64];
    char otherUri[80];
    char prefix[32];
    char otherPrefix[32];
    char local[32];
    char lexical[80];
    char otherLexical[80];
    char expected[256];
    char actual[512];
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3Sequence *result = NULL;
    int ret = -1;

    randomUri(uri, sizeof(uri));
    snprintf(otherUri, sizeof(otherUri), "%s/other", uri);
    randomNCName(local, sizeof(local));
    prefix[0] = 0;
    otherPrefix[0] = 0;
    /* A name in no namespace has no prefix */
    if ((uri[0] != 0) && (randomBelow(4) != 0))
        randomNCName(prefix, sizeof(prefix));
    if ((uri[0] != 0) && (randomBelow(4) != 0))
        randomNCName(otherPrefix, sizeof(otherPrefix));

    if (prefix[0] != 0)
        snprintf(lexical, sizeof(lexical), "%s:%s", prefix, local);
    else
        snprintf(lexical, sizeof(lexical), "%s", local);
    if (otherPrefix[0] != 0)
        snprintf(otherLexical, sizeof(otherLexical), "%s:%s", otherPrefix,
                 local);
    else
        snprintf(otherLexical, sizeof(otherLexical), "%s", local);
    snprintf(expected, sizeof(expected), "string:%s|%s|%s|true|false",
             prefix, local, uri);

    if ((ctx == NULL) || (bindString(ctx, "uri", uri) < 0) ||
        (bindString(ctx, "otherUri", otherUri) < 0) ||
        (bindString(ctx, "lexical", lexical) < 0) ||
        (bindString(ctx, "other", otherLexical) < 0)) {
        xp3TestFail("variables bound");
        goto done;
    }
    result = xp3Evaluate(compiled, ctx, NULL);
    if (result == NULL) {
        xp3TestFail("QName('%s', '%s') failed", uri, lexical);
        goto done;
    }
    describe(result, actual, sizeof(actual));
    if (strcmp(actual, expected) != 0) {
        xp3TestFail("QName('%s', '%s') against '%s'\n  expected: %s\n"
                    "  actual:   %s", uri, lexical, otherLexical, expected,
                    actual);
        goto done;
    }
    ret = 0;

done:
    xp3FreeSequence(result);
    xp3FreeDynamicContext(ctx);
    return(ret);
}

static void
testRandomProperties(void) {
    static const char expr[] =
        "let $q := QName($uri, $lexical) return string-join(("
        "string(prefix-from-QName($q)), local-name-from-QName($q), "
        "namespace-uri-from-QName($q), "
        "string($q eq QName($uri, $other)), "
        "string($q eq QName($otherUri, $other))), '|')";
    xp3StaticContext *sctx = xp3NewStaticContext();
    xp3Expr *compiled = NULL;
    int i;

    if ((sctx == NULL) ||
        (xp3DeclareVariable(sctx, NULL, BAD_CAST "uri") < 0) ||
        (xp3DeclareVariable(sctx, NULL, BAD_CAST "otherUri") < 0) ||
        (xp3DeclareVariable(sctx, NULL, BAD_CAST "lexical") < 0) ||
        (xp3DeclareVariable(sctx, NULL, BAD_CAST "other") < 0)) {
        check(0, "static context created");
        goto done;
    }
    compiled = xp3Compile(sctx, BAD_CAST expr, NULL);
    if (compiled == NULL) {
        check(0, "property expression compiled");
        goto done;
    }
    for (i = 0; i < 2000; i++) {
        if (checkRandomQName(compiled) < 0)
            break;
    }
    check(i == 2000, "QName parts and equality hold for random names");

done:
    xp3FreeExpr(compiled);
    xp3FreeStaticContext(sctx);
}

/*
 * Allocation failures
 */

/* The cast at run time, castable, and every function, unfolded */
static const char xp3AllocExpr[] =
    "string-join(("
    "string(xs:QName(string(item[1]/@name))), "
    "string(item[2]/@name castable as xs:QName), "
    "string(item[4]/@name = xs:QName('plain')), "
    "string(QName('urn:x', 'p:l')), "
    "string(resolve-QName('eg:f', s)), "
    "string(prefix-from-QName(QName('urn:x', 'p:l'))), "
    "local-name-from-QName(QName('urn:x', 'p:l')), "
    "namespace-uri-from-QName(xs:QName(item[1]/@name)), "
    "string(QName('urn:x', 'a:l') eq QName('urn:x', 'b:l')), "
    "string(count(distinct-values((QName('urn:x', 'a:l'), "
    "QName('urn:x', 'b:l')))))"
    "), ' ')";

static const char xp3AllocExpected[] =
    "string:p:a true true p:l eg:f p l " NS_P " true 1";

static void
testAllocationFailures(void) {
    xp3StaticContext *sctx = newContext(XP3_XPATH_31, NULL);
    char actual[1024];
    int i;

    if (sctx == NULL) {
        check(0, "static context created");
        return;
    }
    /* Not folded, so that the evaluation does the work */
    sctx->noOptimize = 1;
    run(sctx, xp3AllocExpr, actual, sizeof(actual));
    if (strcmp(actual, xp3AllocExpected) != 0) {
        xp3TestFail("the QName expression gave %s", actual);
        goto done;
    }

    if (!xp3TestAllocInstall()) {
        xp3TestSkip("this libxml2 ignores xmlMemSetup()");
        xp3TestAllocRestore();
        goto done;
    }
    for (i = 0; i < 5000; i++) {
        xp3TestAllocFailAt(i);
        run(sctx, xp3AllocExpr, actual, sizeof(actual));
        if (!xp3TestAllocFailed()) {
            xp3TestAllocFailAt(-1);
            check(strcmp(actual, xp3AllocExpected) == 0,
                  "the QName expression completes after allocation "
                  "failures");
            break;
        }
        xp3TestAllocFailAt(-1);
        if (strcmp(actual, "error:NO_MEMORY") != 0) {
            xp3TestFail("allocation failure %d gave %s", i, actual);
            break;
        }
    }
    check((i > 0) && (i < 5000), "allocation failure points exercised");
    xp3TestAllocRestore();

done:
    xp3FreeStaticContext(sctx);
}

int
main(void) {
    xmlInitParser();
    qnameDoc = xmlReadMemory(xp3QNameDoc, (int) strlen(xp3QNameDoc),
                             "qname.xml", NULL, 0);
    if (qnameDoc == NULL) {
        xp3TestFail("document parsed");
        return(xp3TestDone());
    }

    XP3_TEST_RUN(testCast);
    XP3_TEST_RUN(testDefaultElementNamespace);
    XP3_TEST_RUN(testPredeclaredPrefixes);
    XP3_TEST_RUN(testLevels);
    XP3_TEST_RUN(testFolding);
    XP3_TEST_RUN(testFreedStaticContext);
    XP3_TEST_RUN(testNotation);
    XP3_TEST_RUN(testFunctions);
    XP3_TEST_RUN(testComparisons);
    XP3_TEST_RUN(testRandomProperties);
    XP3_TEST_RUN(testAllocationFailures);

    xmlFreeDoc(qnameDoc);
    return(xp3TestDone());
}
