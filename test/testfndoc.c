/*
 * testfndoc.c: tests for fn:doc, fn:doc-available, fn:collection and
 * fn:uri-collection, and the document resolver
 *
 * The resolver of these tests serves documents parsed from memory for
 * a few fixed URIs and counts its calls; it reads no file. Results are
 * compared as "type:string value" for each item, or "error:CODE".
 * Every case is evaluated optimized and without optimizing.
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <stdio.h>
#include <string.h>

#include <libxml/parser.h>
#include <libxml/tree.h>
#include <libxml/xmlmemory.h>

#include <libxpath3/xpath3.h>
#include "private/xp3ast.h"
#include "private/xp3context.h"
#include "private/xp3func.h"
#include "private/xp3static.h"
#include "testalloc.h"
#include "testtap.h"

#define HOST "http://example.com/"
#define BASE HOST "dir/index.xml"

static const char xp3DocA[] = "<a><x n='1'/><x n='2'/></a>";
static const char xp3DocB[] = "<b><x n='3'/></b>";
static const char xp3DocContext[] = "<c><x n='0'/></c>";

static xmlDocPtr docA;
static xmlDocPtr docB;
static xmlDocPtr contextDoc;

static void
check(int cond, const char *what) {
    xp3TestCheck(cond, what);
}

/*
 * The resolver
 */

/* What the resolver serves and what it was asked */
typedef struct {
    int calls;
    char last[256];             /* the last URI asked for */
} xp3Served;

/*
 * Serves a.xml and b.xml of HOST, same.xml as a second URI of a.xml,
 * and flip.xml as a.xml on odd calls and b.xml on even ones, so that a
 * second call would show; NULL for anything else.
 */
static xmlDocPtr
resolveFromMemory(const xmlChar *uri, void *userData) {
    xp3Served *served = userData;
    const char *name = (const char *) uri;

    served->calls++;
    snprintf(served->last, sizeof(served->last), "%s", name);
    if ((strcmp(name, HOST "a.xml") == 0) ||
        (strcmp(name, HOST "same.xml") == 0))
        return(docA);
    if (strcmp(name, HOST "b.xml") == 0)
        return(docB);
    if (strcmp(name, HOST "flip.xml") == 0) {
        if (served->calls % 2 == 1)
            return(docA);
        return(docB);
    }
    return(NULL);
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

/* Evaluate a compiled expression with a dynamic context, and describe
 * the result or the error */
static void
evaluate(const xp3Expr *compiled, xp3DynamicContext *ctx, char *out,
         size_t size) {
    xp3Error *err = NULL;
    xp3Sequence *result = xp3Evaluate(compiled, ctx, &err);

    if (result != NULL)
        describe(result, out, size);
    else
        snprintf(out, size, "error:%s", (const char *) xp3ErrorCode(err));
    xp3FreeSequence(result);
    xp3ErrorFree(err);
}

/*
 * A dynamic context with the context document, and the resolver if
 * served isn't NULL. Returns NULL if memory ran out.
 */
static xp3DynamicContext *
newDynamicContext(xp3Served *served) {
    xp3DynamicContext *ctx = xp3NewDynamicContext();

    if (ctx == NULL)
        return(NULL);
    if (xp3SetContextNode(ctx, (xmlNodePtr) contextDoc) < 0) {
        xp3FreeDynamicContext(ctx);
        return(NULL);
    }
    if ((served != NULL) &&
        (xp3SetDocumentResolver(ctx, resolveFromMemory, served) < 0)) {
        xp3FreeDynamicContext(ctx);
        return(NULL);
    }
    return(ctx);
}

/* Compile and evaluate once, and describe the result or the error */
static void
run(const xp3StaticContext *sctx, xp3Served *served, const char *expr,
    char *out, size_t size) {
    xp3DynamicContext *ctx = newDynamicContext(served);
    xp3Error *err = NULL;
    xp3Expr *compiled = NULL;

    if (ctx == NULL) {
        snprintf(out, size, "error:NO_MEMORY");
        return;
    }
    compiled = xp3Compile(sctx, BAD_CAST expr, &err);
    if (compiled != NULL)
        evaluate(compiled, ctx, out, size);
    else
        snprintf(out, size, "error:%s", (const char *) xp3ErrorCode(err));
    xp3FreeExpr(compiled);
    xp3ErrorFree(err);
    xp3FreeDynamicContext(ctx);
}

/* A static context at a level, with a static base URI if one is
 * given */
static xp3StaticContext *
newContext(xp3LanguageLevel level, const char *base) {
    xp3StaticContext *sctx = xp3NewStaticContext();

    if ((sctx == NULL) ||
        (xp3SetStaticContextLanguageLevel(sctx, level) < 0) ||
        (xp3SetBaseURI(sctx, BAD_CAST base) < 0)) {
        xp3FreeStaticContext(sctx);
        return(NULL);
    }
    return(sctx);
}

typedef struct {
    const char *expr;
    const char *expected;
    int calls;                  /* of the resolver, -1 to not check */
} xp3DocCase;

/*
 * Evaluate cases optimized and without optimizing, each with a resolver
 * of its own unless withResolver is 0, and compare the results and the
 * calls of the resolver
 */
static void
checkCases(xp3LanguageLevel level, const char *base, int withResolver,
           const xp3DocCase *cases, size_t count) {
    xp3StaticContext *sctx = newContext(level, base);
    size_t i;

    if (sctx == NULL) {
        check(0, "static context created");
        return;
    }
    for (i = 0; i < count; i++) {
        const xp3DocCase *dc = &cases[i];
        int optimize;

        for (optimize = 1; optimize >= 0; optimize--) {
            const char *how = "";
            xp3Served served;
            xp3Served *resolver = NULL;
            char actual[1024];

            if (!optimize)
                how = " unoptimized";
            memset(&served, 0, sizeof(served));
            if (withResolver)
                resolver = &served;
            sctx->noOptimize = !optimize;
            run(sctx, resolver, dc->expr, actual, sizeof(actual));
            if (strcmp(actual, dc->expected) != 0)
                xp3TestFail("%s%s\n  expected: %s\n  actual:   %s",
                            dc->expr, how, dc->expected, actual);
            if ((dc->calls >= 0) && (served.calls != dc->calls))
                xp3TestFail("%s%s: %d calls of the resolver, expected %d",
                            dc->expr, how, served.calls, dc->calls);
        }
    }
    sctx->noOptimize = 0;
    xp3FreeStaticContext(sctx);
}

#define CHECK_CASES(level, base, withResolver, cases) \
    checkCases(level, base, withResolver, cases, \
               sizeof(cases) / sizeof((cases)[0]))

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

/*
 * fn:doc and fn:doc-available (F&O 3.1, 14.6.1 and 14.6.2)
 */

/* Without a resolver there are no documents, and no I/O */
static const xp3DocCase noResolverCases[] = {
    { "doc('" HOST "a.xml')", "error:FODC0002", 0 },
    { "doc-available('" HOST "a.xml')", "boolean:false", 0 },
    { "doc('a.xml')", "error:FODC0002", 0 },
    { "doc-available('a.xml')", "boolean:false", 0 },
    { "doc('file:///etc/passwd')", "error:FODC0002", 0 },
    { "doc(())", "", 0 },
    { "doc-available(())", "boolean:false", 0 },
    { "doc('%gg')", "error:FODC0005", 0 },
    { "doc-available('%gg')", "boolean:false", 0 }
};

/* A resolver, without a static base URI: a relative URI has no
 * document, without asking the resolver */
static const xp3DocCase noBaseCases[] = {
    { "doc('" HOST "a.xml')/a/x ! string(@n)", "string:1 string:2", 1 },
    { "doc-available('" HOST "b.xml')", "boolean:true", 1 },
    { "doc('a.xml')", "error:FODC0002", 0 },
    { "doc-available('a.xml')", "boolean:false", 0 },
    { "doc('')", "error:FODC0002", 0 },
    { "doc(())", "", 0 },
    { "doc-available(())", "boolean:false", 0 },
    { "doc('" HOST "none.xml')", "error:FODC0002", 1 },
    { "doc-available('" HOST "none.xml')", "boolean:false", 1 },
    /* Not URI references: FODC0005, which 14.6.1 allows, and false */
    { "doc('%gg')", "error:FODC0005", 0 },
    { "doc('http:\\\\invalid>URI\\someURI')", "error:FODC0005", 0 },
    { "doc-available('%gg')", "boolean:false", 0 },
    { "doc-available('" HOST "%gg')", "boolean:false", 0 },
    /* libxml2 parses URIs, not IRIs */
    { "doc('" HOST "\xC3\xA9.xml')", "error:FODC0005", 0 },
    { "doc-available('" HOST "\xC3\xA9.xml')", "boolean:false", 0 },
    /* The argument is xs:string? */
    { "doc(xs:anyURI('" HOST "b.xml')) ! name(*)", "string:b", 1 },
    { "doc(xs:untypedAtomic('" HOST "b.xml')) ! name(*)", "string:b", 1 },
    { "doc(1)", "error:XPTY0004", 0 },
    { "doc(('a', 'b'))", "error:XPTY0004", 0 },
    { "doc-available(2)", "error:XPTY0004", 0 },
    { "doc()", "error:XPST0017", 0 },
    { "doc('a', 'b')", "error:XPST0017", 0 }
};

/* A resolver and a static base URI: relative URIs are resolved with
 * libxml2, as fn:resolve-uri resolves them */
static const xp3DocCase baseCases[] = {
    { "doc('../a.xml')/a/x[2] ! string(@n)", "string:2", 1 },
    { "doc('/b.xml')/b/x ! string(@n)", "string:3", 1 },
    { "doc('sub/../../a.xml') is doc('" HOST "a.xml')", "boolean:true",
      1 },
    { "doc-available('../b.xml')", "boolean:true", 1 },
    { "doc-available('b.xml')", "boolean:false", 1 },
    { "doc('b.xml')", "error:FODC0002", 1 },
    /* The fragment identifier is part of the URI the resolver gets */
    { "doc-available('../a.xml#x')", "boolean:false", 1 },
    /* libxml2 writes a decoded server back as it is, which can give a
     * result that doesn't parse */
    { "doc-available('//%5B/x')", "boolean:false", 0 },
    { "doc('//%5B/x')", "error:FODC0002", 0 },
    { "doc-available('//h%3A/x')", "boolean:false", 0 },
    { "doc('//h%3A/x')", "error:FODC0002", 0 },
    /* An absolute URI is asked for as it is */
    { "doc('" HOST "a.xml') ! name(*)", "string:a", 1 }
};

/* A resolver and a static base URI that is not hierarchical, which
 * xp3SetBaseURI() takes: a relative reference is not resolved against
 * it, on any libxml2 version, so there is no absolute URI to ask the
 * resolver for. The empty reference, which gives the base itself, and
 * an absolute one are asked for. */
static const xp3DocCase opaqueBaseCases[] = {
    { "doc('a.xml')", "error:FODC0002", 0 },
    { "doc-available('a.xml')", "boolean:false", 0 },
    { "doc('../a.xml')", "error:FODC0002", 0 },
    { "doc-available('/a.xml')", "boolean:false", 0 },
    { "doc('#x')", "error:FODC0002", 0 },
    { "doc-available('#x')", "boolean:false", 0 },
    { "doc('?q')", "error:FODC0002", 0 },
    { "doc-available('?q')", "boolean:false", 0 },
    { "doc-available('//example.com/a.xml')", "boolean:false", 0 },
    { "doc-available('')", "boolean:false", 1 },
    { "doc('" HOST "a.xml') ! name(*)", "string:a", 1 },
    { "doc-available('" HOST "b.xml')", "boolean:true", 1 }
};

static void
testDoc(void) {
    CHECK_CASES(XP3_XPATH_31, NULL, 0, noResolverCases);
    CHECK_CASES(XP3_XPATH_31, BASE, 0, noResolverCases);
    CHECK_CASES(XP3_XPATH_31, NULL, 1, noBaseCases);
    CHECK_CASES(XP3_XPATH_31, BASE, 1, baseCases);
    CHECK_CASES(XP3_XPATH_31, "urn:x:y", 1, opaqueBaseCases);
    CHECK_CASES(XP3_XPATH_31, "mailto:a@example.com", 1, opaqueBaseCases);
}

/* The URI the resolver gets: absolute, resolved by libxml2. The empty
 * reference against a base that is not hierarchical gives the base as
 * it is, fragment identifier included, as libxml2 from 2.13 on does. */
static void
testResolvedUri(void) {
    static const struct {
        const char *base;
        const char *expr;
        const char *uri;
    } cases[] = {
        { BASE, "doc-available('x.xml')", HOST "dir/x.xml" },
        { BASE, "doc-available('../x.xml')", HOST "x.xml" },
        { BASE, "doc-available('./y/../x.xml?q#f')", HOST "dir/x.xml?q#f" },
        { BASE, "doc-available('//h%2Fx/p')", "http://h/x/p" },
        { BASE, "doc-available('urn:example:x')", "urn:example:x" },
        { BASE, "doc-available('HTTP://example.com/x')",
          "HTTP://example.com/x" },
        { "urn:x:y", "doc-available('')", "urn:x:y" },
        { "urn:x:y#f", "doc-available('')", "urn:x:y#f" },
        { "mailto:a@example.com?q#f", "doc-available('')",
          "mailto:a@example.com?q#f" }
    };
    size_t i;

    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        xp3StaticContext *sctx = newContext(XP3_XPATH_31, cases[i].base);
        xp3Served served;
        char actual[256];

        if (sctx == NULL) {
            check(0, "static context created");
            return;
        }
        memset(&served, 0, sizeof(served));
        run(sctx, &served, cases[i].expr, actual, sizeof(actual));
        if ((served.calls != 1) || (strcmp(served.last, cases[i].uri) != 0))
            xp3TestFail("%s against %s asked %d times, last for %s, "
                        "expected %s", cases[i].expr, cases[i].base,
                        served.calls, served.last, cases[i].uri);
        xp3FreeStaticContext(sctx);
    }
}

/* An invalid URI: false from fn:doc-available and FODC0005 from fn:doc
 * at every level, as in F&O 3.1, though F&O 1.0 and 3.0 named
 * FODC0005 for fn:doc-available too */
static const xp3DocCase invalidUriCases[] = {
    { "doc-available('%gg')", "boolean:false", 0 },
    { "doc-available(':/')", "boolean:false", 0 },
    { "doc-available('" HOST "a.xml')", "boolean:true", 1 },
    { "doc-available('none.xml')", "boolean:false", 1 },
    { "doc('%gg')", "error:FODC0005", 0 },
    { "doc(':/')", "error:FODC0005", 0 }
};

static void
testInvalidUriLevels(void) {
    CHECK_CASES(XP3_XPATH_31, BASE, 1, invalidUriCases);
    CHECK_CASES(XP3_XPATH_30, BASE, 1, invalidUriCases);
    CHECK_CASES(XP3_XPATH_20, BASE, 1, invalidUriCases);
}

/*
 * Stability (F&O 3.1, 14.6.1): in one evaluation, a URI gives the same
 * document, or none, and the resolver is asked once
 */
static const xp3DocCase stabilityCases[] = {
    { "doc('../a.xml') is doc('../a.xml')", "boolean:true", 1 },
    { "doc('../a.xml') is doc('" HOST "a.xml')", "boolean:true", 1 },
    /* flip.xml would give the other document on a second call */
    { "doc('../flip.xml') is doc('../flip.xml')", "boolean:true", 1 },
    { "for $i in 1 to 5 return doc('../flip.xml')/*/name()",
      "string:a string:a string:a string:a string:a", 1 },
    /* A NULL answer is kept too */
    { "(doc-available('none.xml'), doc-available('none.xml'))",
      "boolean:false boolean:false", 1 },
    { "for $i in 1 to 3 return doc-available('none.xml')",
      "boolean:false boolean:false boolean:false", 1 },
    /* fn:doc-available, then fn:doc */
    { "if (doc-available('../flip.xml')) then doc('../flip.xml')/*/name() "
      "else 'none'", "string:a", 1 },
    { "(doc-available('none.xml'), doc('none.xml'))", "error:FODC0002", 1 },
    /* Two URIs, one document: the same node */
    { "doc('../a.xml') is doc('../same.xml')", "boolean:true", 2 },
    { "count(doc('../a.xml')//x | doc('../same.xml')//x)", "integer:2",
      2 },
    { "doc('../a.xml') is doc('../b.xml')", "boolean:false", 2 }
};

static void
testStability(void) {
    CHECK_CASES(XP3_XPATH_31, BASE, 1, stabilityCases);
}

/* Each evaluation asks again, also with the same dynamic context */
static void
testEachEvaluationAsks(void) {
    xp3StaticContext *sctx = newContext(XP3_XPATH_31, BASE);
    xp3DynamicContext *ctx = NULL;
    xp3Expr *compiled = NULL;
    xp3Served served;
    char first[256];
    char second[256];

    memset(&served, 0, sizeof(served));
    if (sctx == NULL) {
        check(0, "static context created");
        goto done;
    }
    ctx = newDynamicContext(&served);
    compiled = xp3Compile(sctx, BAD_CAST "doc('../flip.xml')/*/name()",
                          NULL);
    if ((ctx == NULL) || (compiled == NULL)) {
        check(0, "compiled");
        goto done;
    }
    evaluate(compiled, ctx, first, sizeof(first));
    evaluate(compiled, ctx, second, sizeof(second));
    check(served.calls == 2, "the resolver is asked once per evaluation");
    check(strcmp(first, "string:a") == 0, "the first answer");
    check(strcmp(second, "string:b") == 0,
          "the second evaluation gets the second answer");

done:
    xp3FreeExpr(compiled);
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(sctx);
}

/* fn:doc with a constant argument is not folded: it reaches the
 * resolver on every evaluation, never while compiling */
static void
testNotFolded(void) {
    static const char *const calls[] = {
        "doc('" HOST "a.xml')",
        "doc-available('" HOST "a.xml')",
        "count(doc('" HOST "a.xml')//x) + 1",
        "doc(())",
        "collection()",
        "collection('" HOST "c')",
        "uri-collection('" HOST "c')"
    };
    xp3StaticContext *sctx = newContext(XP3_XPATH_31, BASE);
    xp3DynamicContext *ctx = NULL;
    xp3Expr *compiled = NULL;
    xp3Served served;
    char actual[256];
    size_t i;
    int j;

    memset(&served, 0, sizeof(served));
    if (sctx == NULL) {
        check(0, "static context created");
        return;
    }
    for (i = 0; i < sizeof(calls) / sizeof(calls[0]); i++) {
        if (isFolded(sctx, calls[i]) != 0)
            xp3TestFail("%s is folded", calls[i]);
    }

    ctx = newDynamicContext(&served);
    compiled = xp3Compile(sctx, BAD_CAST "count(doc('" HOST "a.xml')//x)",
                          NULL);
    if ((ctx == NULL) || (compiled == NULL)) {
        check(0, "compiled");
        goto done;
    }
    check(served.calls == 0, "not asked while compiling");
    for (j = 0; j < 3; j++)
        evaluate(compiled, ctx, actual, sizeof(actual));
    check(strcmp(actual, "integer:2") == 0, "the document is read");
    check(served.calls == 3, "asked once per evaluation");

done:
    xp3FreeExpr(compiled);
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(sctx);
}

/*
 * Document order across documents: stable in an evaluation, whichever
 * operand comes first, for the context document too
 */
#define LET_DOCS \
    "let $a := doc('../a.xml')//x, $b := doc('../b.xml')//x, $c := //x " \
    "return "

static const xp3DocCase orderCases[] = {
    { LET_DOCS "deep-equal(($a | $b) ! generate-id(), "
      "($b | $a) ! generate-id())", "boolean:true", 2 },
    { LET_DOCS "deep-equal(($a | $b | $c) ! generate-id(), "
      "($c | $b | $a) ! generate-id())", "boolean:true", 2 },
    { LET_DOCS "($a[1] << $b[1]) ne ($b[1] << $a[1])", "boolean:true", 2 },
    { LET_DOCS "($a[1] << $c[1]) ne ($c[1] << $a[1])", "boolean:true", 2 },
    { LET_DOCS "($a[1] << $a[2]) and not($a[2] << $a[1])", "boolean:true",
      2 },
    /* Whatever the order of the documents, each keeps its own */
    { LET_DOCS "string-join(($a | $b)[root() is root($a[1])] ! @n, ' ')",
      "string:1 2", 2 },
    { LET_DOCS "string-join(($b | $a)[root() is root($a[1])] ! @n, ' ')",
      "string:1 2", 2 },
    { LET_DOCS "count(($a | $b) intersect $b)", "integer:1", 2 },
    { LET_DOCS "count(($a | $b | $c) except ($a, $c))", "integer:1", 2 },
    { LET_DOCS "deep-equal((($b, $a, $c)/.) ! generate-id(), "
      "($a | $b | $c) ! generate-id())", "boolean:true", 2 },
    { LET_DOCS "count(($b, $a, $c, $a)/..)", "integer:3", 2 },
    /* A path from both documents, in both orders */
    { "deep-equal((doc('../b.xml'), doc('../a.xml'))//x ! generate-id(), "
      "(doc('../a.xml'), doc('../b.xml'))//x ! generate-id())",
      "boolean:true", 2 },
    { "count((doc('../b.xml'), doc('../a.xml'), /)//x)", "integer:4", 2 }
};

static void
testDocumentOrder(void) {
    CHECK_CASES(XP3_XPATH_31, BASE, 1, orderCases);
}

/* The nodes of a resolved document in a result stay valid after the
 * evaluation, its expression and its contexts are freed, until the
 * application frees the document */
static void
testResultOutlivesEvaluation(void) {
    xp3StaticContext *sctx = newContext(XP3_XPATH_31, BASE);
    xp3DynamicContext *ctx = NULL;
    xp3Expr *compiled = NULL;
    xp3Sequence *result = NULL;
    xp3Served served;
    char actual[256];

    memset(&served, 0, sizeof(served));
    ctx = newDynamicContext(&served);
    if (sctx != NULL)
        compiled = xp3Compile(sctx, BAD_CAST "doc('../a.xml')//x/@n", NULL);
    if (compiled != NULL)
        result = xp3Evaluate(compiled, ctx, NULL);
    xp3FreeExpr(compiled);
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(sctx);
    if (result == NULL) {
        check(0, "evaluated");
        return;
    }
    describe(result, actual, sizeof(actual));
    check(strcmp(actual, "node:1 node:2") == 0,
          "the attributes are read after the evaluation");
    check(xp3SequenceNode(result, 0)->doc == docA,
          "they are the application's nodes");
    xp3FreeSequence(result);
}

/*
 * Limits
 */

/* At most XP3_MAX_DOC_URIS URIs per evaluation, answered or not; a URI
 * asked again doesn't count */
static void
testDocumentCap(void) {
    xp3StaticContext *sctx = newContext(XP3_XPATH_31, BASE);
    char expr[256];
    char actual[256];
    char expected[64];
    xp3Served served;

    if (sctx == NULL) {
        check(0, "static context created");
        return;
    }
    snprintf(expr, sizeof(expr), "count((1 to %d) ! doc-available('n' || "
             "string(.))[not(.)])", XP3_MAX_DOC_URIS);
    snprintf(expected, sizeof(expected), "integer:%d", XP3_MAX_DOC_URIS);
    memset(&served, 0, sizeof(served));
    run(sctx, &served, expr, actual, sizeof(actual));
    check(strcmp(actual, expected) == 0, "the cap is allowed");
    check(served.calls == XP3_MAX_DOC_URIS, "every URI asked once");

    snprintf(expr, sizeof(expr), "count((0 to %d) ! doc-available('n' || "
             "string(.)))", XP3_MAX_DOC_URIS);
    memset(&served, 0, sizeof(served));
    run(sctx, &served, expr, actual, sizeof(actual));
    check(strcmp(actual, "error:XPDY0130") == 0, "one more is XPDY0130");
    check(served.calls == XP3_MAX_DOC_URIS, "and isn't asked for");

    memset(&served, 0, sizeof(served));
    run(sctx, &served, "count((1 to 5000) ! doc('../a.xml'))", actual,
        sizeof(actual));
    check(strcmp(actual, "integer:5000") == 0,
          "the same URI again doesn't count");
    check(served.calls == 1, "nor is it asked again");
    xp3FreeStaticContext(sctx);
}

/* A call of the resolver costs XP3_DOC_RESOLVER_STEPS steps, counted
 * before the call */
static void
testSteps(void) {
    xp3StaticContext *sctx = newContext(XP3_XPATH_31, BASE);
    xp3DynamicContext *ctx = NULL;
    xp3Expr *compiled = NULL;
    xp3Served served;
    char actual[256];

    memset(&served, 0, sizeof(served));
    if (sctx == NULL) {
        check(0, "static context created");
        return;
    }
    ctx = newDynamicContext(&served);
    compiled = xp3Compile(sctx, BAD_CAST "doc('../a.xml') ! name(*)", NULL);
    if ((ctx == NULL) || (compiled == NULL)) {
        check(0, "compiled");
        goto done;
    }
    xp3SetMaxSteps(ctx, XP3_DOC_RESOLVER_STEPS / 2);
    evaluate(compiled, ctx, actual, sizeof(actual));
    check(strcmp(actual, "error:XPDY0130") == 0, "a call takes steps");
    check(served.calls == 0, "the resolver isn't called past the limit");
    xp3SetMaxSteps(ctx, XP3_DOC_RESOLVER_STEPS * 2);
    evaluate(compiled, ctx, actual, sizeof(actual));
    check(strcmp(actual, "string:a") == 0, "within the limit");
    check(served.calls == 1, "it is called");

done:
    xp3FreeExpr(compiled);
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(sctx);
}

/* Setting the resolver to NULL again: no documents, no calls */
static void
testResolverUnset(void) {
    xp3StaticContext *sctx = newContext(XP3_XPATH_31, BASE);
    xp3DynamicContext *ctx = NULL;
    xp3Expr *compiled = NULL;
    xp3Served served;
    char actual[256];

    memset(&served, 0, sizeof(served));
    check(xp3SetDocumentResolver(NULL, resolveFromMemory, &served) == -1,
          "xp3SetDocumentResolver() without a context fails");
    if (sctx == NULL) {
        check(0, "static context created");
        return;
    }
    ctx = newDynamicContext(&served);
    compiled = xp3Compile(sctx, BAD_CAST "doc-available('../a.xml')", NULL);
    if ((ctx == NULL) || (compiled == NULL)) {
        check(0, "compiled");
        goto done;
    }
    evaluate(compiled, ctx, actual, sizeof(actual));
    check(strcmp(actual, "boolean:true") == 0, "available while set");
    check(xp3SetDocumentResolver(ctx, NULL, NULL) == 0, "unset");
    evaluate(compiled, ctx, actual, sizeof(actual));
    check(strcmp(actual, "boolean:false") == 0, "not after unsetting it");
    check(served.calls == 1, "nor is the resolver called");

done:
    xp3FreeExpr(compiled);
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(sctx);
}

/*
 * fn:collection and fn:uri-collection (F&O 3.1, 14.6.3 and 14.6.4):
 * no collections, and the empty sequence asks for the default one
 */
static const xp3DocCase collection31Cases[] = {
    { "collection()", "error:FODC0002", 0 },
    { "collection(())", "error:FODC0002", 0 },
    { "collection('" HOST "a.xml')", "error:FODC0002", 0 },
    { "collection('c')", "error:FODC0002", 0 },
    { "collection('%gg')", "error:FODC0002", 0 },
    { "uri-collection()", "error:FODC0002", 0 },
    { "uri-collection(())", "error:FODC0002", 0 },
    { "uri-collection('c')", "error:FODC0002", 0 },
    { "collection(1)", "error:XPTY0004", 0 },
    { "collection('a', 'b')", "error:XPST0017", 0 }
};

/* The same codes at XPath 2.0, though F&O 1.0 named FODC0004 for a URI
 * without a collection; fn:uri-collection doesn't exist there */
static const xp3DocCase collection20Cases[] = {
    { "collection()", "error:FODC0002", 0 },
    { "collection(())", "error:FODC0002", 0 },
    { "collection('" HOST "a.xml')", "error:FODC0002", 0 },
    { "collection('c')", "error:FODC0002", 0 },
    { "collection('%gg')", "error:FODC0002", 0 },
    { "uri-collection()", "error:XPST0017", 0 },
    { "uri-collection('c')", "error:XPST0017", 0 }
};

static void
testCollections(void) {
    CHECK_CASES(XP3_XPATH_31, BASE, 1, collection31Cases);
    CHECK_CASES(XP3_XPATH_30, BASE, 1, collection31Cases);
    CHECK_CASES(XP3_XPATH_31, NULL, 0, collection31Cases);
    CHECK_CASES(XP3_XPATH_20, BASE, 1, collection20Cases);
}

/*
 * Allocation failures
 */

/* Enough URIs for the table of the evaluation to grow, as libxml2's
 * hash tables start with 8 slots, documents found and not, and the
 * error paths */
static const char xp3AllocExpr[] =
    "string-join(("
    "string(count((1 to 40) ! doc-available('n' || string(.)))), "
    "doc('../a.xml')//x ! string(@n), "
    "string(doc-available('" HOST "b.xml')), "
    "string(doc('../a.xml') is doc('../same.xml')), "
    "string(doc-available('%gg'))"
    "), ' ')";

static const char xp3AllocExpected[] = "string:40 1 2 true true false";

/* Against a static base URI that is not hierarchical */
static const char xp3AllocOpaqueExpr[] =
    "string-join(("
    "string(doc-available('')), "
    "string(doc-available('a.xml')), "
    "string(doc-available('" HOST "b.xml'))"
    "), ' ')";

static const char xp3AllocOpaqueExpected[] = "string:false false true";

/* Evaluate expr with the n-th allocation failing, for each n until it
 * completes; each run must fail with NO_MEMORY or give expected */
static void
checkAllocationFailures(const char *base, const char *expr,
                        const char *expected) {
    xp3StaticContext *sctx = newContext(XP3_XPATH_31, base);
    xp3Served served;
    char actual[1024];
    int i;

    if (sctx == NULL) {
        check(0, "static context created");
        return;
    }
    sctx->noOptimize = 1;
    memset(&served, 0, sizeof(served));
    run(sctx, &served, expr, actual, sizeof(actual));
    if (strcmp(actual, expected) != 0) {
        xp3TestFail("the expression gave %s", actual);
        goto done;
    }

    if (!xp3TestAllocInstall()) {
        xp3TestSkip("this libxml2 ignores xmlMemSetup()");
        xp3TestAllocRestore();
        goto done;
    }
    for (i = 0; i < 5000; i++) {
        memset(&served, 0, sizeof(served));
        xp3TestAllocFailAt(i);
        run(sctx, &served, expr, actual, sizeof(actual));
        if (!xp3TestAllocFailed()) {
            xp3TestAllocFailAt(-1);
            check(strcmp(actual, expected) == 0,
                  "the expression completes after allocation failures");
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

static void
testAllocationFailures(void) {
    checkAllocationFailures(BASE, xp3AllocExpr, xp3AllocExpected);
    checkAllocationFailures("urn:x:y", xp3AllocOpaqueExpr,
                            xp3AllocOpaqueExpected);
}

static xmlDocPtr
parseDoc(const char *xml, const char *url) {
    return(xmlReadMemory(xml, (int) strlen(xml), url, NULL, 0));
}

int
main(void) {
    xmlInitParser();
    docA = parseDoc(xp3DocA, "a.xml");
    docB = parseDoc(xp3DocB, "b.xml");
    contextDoc = parseDoc(xp3DocContext, "context.xml");
    if ((docA == NULL) || (docB == NULL) || (contextDoc == NULL)) {
        xp3TestFail("documents parsed");
    } else {
        XP3_TEST_RUN(testDoc);
        XP3_TEST_RUN(testResolvedUri);
        XP3_TEST_RUN(testInvalidUriLevels);
        XP3_TEST_RUN(testStability);
        XP3_TEST_RUN(testEachEvaluationAsks);
        XP3_TEST_RUN(testNotFolded);
        XP3_TEST_RUN(testDocumentOrder);
        XP3_TEST_RUN(testResultOutlivesEvaluation);
        XP3_TEST_RUN(testDocumentCap);
        XP3_TEST_RUN(testSteps);
        XP3_TEST_RUN(testResolverUnset);
        XP3_TEST_RUN(testCollections);
        XP3_TEST_RUN(testAllocationFailures);
    }
    xmlFreeDoc(docA);
    xmlFreeDoc(docB);
    xmlFreeDoc(contextDoc);
    return(xp3TestDone());
}
