/*
 * testfnmisc.c: tests for fn:unordered, fn:nilled, fn:trace, the static
 * base URI with fn:static-base-uri and fn:resolve-uri, and fn:id,
 * fn:element-with-id and fn:idref
 *
 * Results are compared as "type:string value" for each item, or
 * "error:CODE". Every case is evaluated optimized and without
 * optimizing, so a folded call must give what the evaluation gives.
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
#include "private/xp3static.h"
#include "testalloc.h"
#include "testtap.h"

#define BASE "http://www.example.com/dir/doc.xml"

/*
 * IDs from a DTD: e/@id is an ID, e/@ref an IDREF and e/@refs IDREFS,
 * and the same for p:e with prefixed names. The values with spaces are
 * normalized by the parser, as for any attribute the DTD gives a type
 * other than CDATA. e/@other is CDATA, so never an IDREF.
 */
static const char xp3DtdDoc[] =
    "<!DOCTYPE doc [\n"
    "<!ATTLIST e id ID #IMPLIED ref IDREF #IMPLIED refs IDREFS #IMPLIED>\n"
    "<!ATTLIST p:e p:id ID #IMPLIED p:ref IDREF #IMPLIED>\n"
    "]>\n"
    "<doc xmlns:p='urn:p'>"
    "<e id='a' n='1'/>"
    "<e id='b' n='2' ref='a'/>"
    "<e id=' c ' n='3' refs=' a  b '/>"
    "<e n='4' ref='c' refs='c a'/>"
    "<x xml:id='d' n='5'><e n='8' refs='d'/></x>"
    "<p:e p:id='f' n='6' p:ref='a'/>"
    "<e n='9' other='a'/>"
    "</doc>";

/* The examples of F&O 3.1, 14.5.1 and 14.5.2, without the schema
 * validation, which libxpath3 doesn't do */
static const char xp3XmlIdDoc[] =
    "<employee xml:id='ID21256' "
    "xmlns:xsi='http://www.w3.org/2001/XMLSchema-instance' "
    "xmlns:xs='http://www.w3.org/2001/XMLSchema'>"
    "<empnr xsi:type='xs:ID'>E21256</empnr>"
    "<first>John</first><last>Brown</last>"
    "</employee>";

/* The example of F&O 3.1, 14.5.3, with the references as attributes a
 * DTD declares as IDREF instead of elements a schema types */
static const char xp3IdrefDoc[] =
    "<!DOCTYPE employees [\n"
    "<!ATTLIST deputy ref IDREF #IMPLIED>\n"
    "<!ATTLIST manager ref IDREF #IMPLIED>\n"
    "]>\n"
    "<employees>"
    "<employee xml:id='ID21256'><empnr>E21256</empnr>"
    "<first>Anil</first><last>Singh</last><deputy ref='ID30561'/>"
    "</employee>"
    "<employee xml:id='ID30561'><empnr>E30561</empnr>"
    "<first>John</first><last>Brown</last><manager ref='ID21256'/>"
    "</employee>"
    "</employees>";

/* The same IDs twice, from a DTD and from xml:id; the parser keeps the
 * first of each */
static const char xp3DuplicateDoc[] =
    "<!DOCTYPE r [<!ATTLIST e id ID #IMPLIED>]>"
    "<r><e id='a' n='1'/><e id='a' n='2'/>"
    "<e xml:id='b' n='3'/><e xml:id='b' n='4'/></r>";

/* No DTD: id and ref are plain attributes */
static const char xp3PlainDoc[] =
    "<r><e id='a' ref='a' n='1'/><e xml:id='b' n='2' xsi:nil='true' "
    "xmlns:xsi='http://www.w3.org/2001/XMLSchema-instance'>t</e>"
    "<!--c--><?pi x?></r>";

/* A second document with the same ID as the first */
static const char xp3OtherDoc[] = "<o><e xml:id='a' n='other'/></o>";

static xmlDocPtr dtdDoc;
static xmlDocPtr xmlIdDoc;
static xmlDocPtr idrefDoc;
static xmlDocPtr duplicateDoc;
static xmlDocPtr plainDoc;
static xmlDocPtr otherDoc;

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

/* Bind a node to a variable */
static int
bindNode(xp3DynamicContext *ctx, const char *name, xmlNodePtr node) {
    xp3Sequence *seq = xp3NewNodeSequence(&node, 1);
    int ret;

    if (seq == NULL)
        return(-1);
    ret = xp3BindVariable(ctx, NULL, BAD_CAST name, seq);
    xp3FreeSequence(seq);
    return(ret);
}

/* Where an expression is evaluated: the context node, NULL for none,
 * and $other, a node of the second document */
typedef struct {
    xmlNodePtr node;
    xmlNodePtr other;
} xp3Where;

/* Compile and evaluate, and describe the result or the error */
static void
run(const xp3StaticContext *sctx, const xp3Where *where, const char *expr,
    char *out, size_t size) {
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3Error *err = NULL;
    xp3Expr *compiled = NULL;
    xp3Sequence *result = NULL;

    if ((ctx == NULL) || (xp3SetContextNode(ctx, where->node) < 0) ||
        (bindNode(ctx, "other", where->other) < 0)) {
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
checkEval(xp3StaticContext *sctx, const xp3Where *where, const char *expr,
          const char *expected) {
    char actual[2048];
    char plain[2048];

    run(sctx, where, expr, actual, sizeof(actual));
    sctx->noOptimize = 1;
    run(sctx, where, expr, plain, sizeof(plain));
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

/* A static context at a level, with $other declared and a static base
 * URI if one is given */
static xp3StaticContext *
newContext(xp3LanguageLevel level, const char *base) {
    xp3StaticContext *sctx = xp3NewStaticContext();

    if ((sctx == NULL) ||
        (xp3SetStaticContextLanguageLevel(sctx, level) < 0) ||
        (xp3DeclareVariable(sctx, NULL, BAD_CAST "other") < 0) ||
        (xp3SetBaseURI(sctx, BAD_CAST base) < 0)) {
        xp3FreeStaticContext(sctx);
        return(NULL);
    }
    return(sctx);
}

/* Evaluate cases with the root element of a document as the context
 * node, or without one for a NULL document */
static void
checkCases(xp3LanguageLevel level, const char *base, xmlDocPtr doc,
           const xp3EvalCase *cases, size_t count) {
    xp3StaticContext *sctx = newContext(level, base);
    xp3Where where;
    size_t i;

    if (sctx == NULL) {
        check(0, "static context created");
        return;
    }
    where.node = NULL;
    if (doc != NULL)
        where.node = xmlDocGetRootElement(doc);
    where.other = xmlDocGetRootElement(otherDoc);
    for (i = 0; i < count; i++)
        checkEval(sctx, &where, cases[i].expr, cases[i].expected);
    xp3FreeStaticContext(sctx);
}

#define CHECK_CASES(level, base, doc, cases) \
    checkCases(level, base, doc, cases, sizeof(cases) / sizeof((cases)[0]))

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
 * fn:unordered (F&O 3.1, 14.1.9) and fn:nilled (2.2)
 */

static const xp3EvalCase unorderedCases[] = {
    { "unordered((1, 'a', 2.5))", "integer:1 string:a decimal:2.5" },
    { "unordered(())", "" },
    { "unordered(1 to 3)", "integer:1 integer:2 integer:3" },
    { "count(unordered(//e))", "integer:2" },
    { "unordered(error())", "error:FOER0000" },
    { "unordered()", "error:XPST0017" },
    { "unordered(1, 2)", "error:XPST0017" }
};

static const xp3EvalCase nilledCases[] = {
    /* An untyped element is not nilled, also with xsi:nil */
    { "nilled(e[1])", "boolean:false" },
    { "nilled(e[2])", "boolean:false" },
    { "e[1]/nilled()", "boolean:false" },
    { "nilled(())", "" },
    { "nilled(e[1]/@n)", "" },
    { "nilled(e[2]/text())", "" },
    { "nilled(comment())", "" },
    { "nilled(processing-instruction())", "" },
    { "nilled(/)", "" },
    { "e[1]/@n/nilled()", "" },
    { "nilled(1)", "error:XPTY0004" },
    { "1 ! nilled()", "error:XPTY0004" },
    { "nilled((), 1)", "error:XPST0017" }
};

static void
testUnorderedAndNilled(void) {
    CHECK_CASES(XP3_XPATH_31, NULL, plainDoc, unorderedCases);
    CHECK_CASES(XP3_XPATH_20, NULL, plainDoc, unorderedCases);
    CHECK_CASES(XP3_XPATH_31, NULL, plainDoc, nilledCases);
}

static const xp3EvalCase nilledLevelCases[] = {
    /* nilled#0 is new in 3.0 */
    { "nilled()", "error:XPST0017" },
    { "nilled(e[1])", "boolean:false" }
};

static const xp3EvalCase nilledNoFocusCases[] = {
    { "nilled()", "error:XPDY0002" }
};

static void
testNilledLevels(void) {
    CHECK_CASES(XP3_XPATH_20, NULL, plainDoc, nilledLevelCases);
    CHECK_CASES(XP3_XPATH_30, NULL, NULL, nilledNoFocusCases);
}

/*
 * fn:trace (F&O 3.1, 3.2.1)
 */

/* What the trace function was called with, as "label=value" for each
 * call, the label "-" for none */
typedef struct {
    int calls;
    char log[1024];
} xp3TraceLog;

static void
traceCollect(const xp3Sequence *value, const xmlChar *label,
             void *userData) {
    xp3TraceLog *log = userData;
    char described[512];
    char entry[600];
    const char *name = "-";

    if (label != NULL)
        name = (const char *) label;
    describe(value, described, sizeof(described));
    snprintf(entry, sizeof(entry), "%s=%s;", name, described);
    log->calls++;
    if (strlen(log->log) + strlen(entry) < sizeof(log->log))
        strcat(log->log, entry);
}

/* Evaluate an expression compiled once, a number of times, with the
 * trace function, and describe the last result */
static void
traceRun(const xp3Expr *compiled, int times, xp3TraceLog *log,
         char *out, size_t size) {
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    int i;

    memset(log, 0, sizeof(*log));
    out[0] = 0;
    if ((ctx == NULL) || (xp3SetTraceFunc(ctx, traceCollect, log) < 0) ||
        (xp3SetContextNode(ctx, xmlDocGetRootElement(dtdDoc)) < 0)) {
        snprintf(out, size, "error:NO_MEMORY");
        xp3FreeDynamicContext(ctx);
        return;
    }
    for (i = 0; i < times; i++) {
        xp3Error *err = NULL;
        xp3Sequence *result = xp3Evaluate(compiled, ctx, &err);

        if (result != NULL)
            describe(result, out, size);
        else
            snprintf(out, size, "error:%s",
                     (const char *) xp3ErrorCode(err));
        xp3FreeSequence(result);
        xp3ErrorFree(err);
    }
    xp3FreeDynamicContext(ctx);
}

typedef struct {
    const char *expr;
    const char *expected;       /* the result */
    const char *log;            /* the calls of the trace function */
} xp3TraceCase;

static const xp3TraceCase traceCases[] = {
    /* The example of 3.2.1: the value and the label */
    { "let $v := 124.84 return trace($v, 'the value of $v is:')",
      "decimal:124.84", "the value of $v is:=decimal:124.84;" },
    { "trace(1 to 3, 'r')", "integer:1 integer:2 integer:3",
      "r=integer:1 integer:2 integer:3;" },
    { "trace((), 'empty')", "", "empty=;" },
    { "trace(e[1]/@n, 'node')", "node:1", "node=node:1;" },
    /* trace#1 has no label */
    { "trace('x')", "string:x", "-=string:x;" },
    /* In the order of evaluation, once per call */
    { "(trace('a', 'first'), trace('b', 'second'))",
      "string:a string:b", "first=string:a;second=string:b;" },
    { "for $i in 1 to 3 return trace($i * 2, 'i')",
      "integer:2 integer:4 integer:6",
      "i=integer:2;i=integer:4;i=integer:6;" },
    { "trace(trace(2 + 2, 'inner'), 'outer')", "integer:4",
      "inner=integer:4;outer=integer:4;" },
    /* An error in the argument comes first */
    { "trace(error(), 'x')", "error:FOER0000", "" },
    { "trace(1, 2)", "error:XPTY0004", "" }
};

static void
testTrace(void) {
    xp3StaticContext *sctx = newContext(XP3_XPATH_31, NULL);
    size_t i;

    if (sctx == NULL) {
        check(0, "static context created");
        return;
    }
    for (i = 0; i < sizeof(traceCases) / sizeof(traceCases[0]); i++) {
        const xp3TraceCase *tc = &traceCases[i];
        int optimize;

        for (optimize = 1; optimize >= 0; optimize--) {
            xp3Expr *compiled;
            xp3TraceLog log;
            char actual[1024];

            sctx->noOptimize = !optimize;
            compiled = xp3Compile(sctx, BAD_CAST tc->expr, NULL);
            if (compiled == NULL) {
                if (strcmp(tc->expected, "error:XPTY0004") != 0)
                    xp3TestFail("%s doesn't compile", tc->expr);
                continue;
            }
            traceRun(compiled, 1, &log, actual, sizeof(actual));
            xp3FreeExpr(compiled);
            if (strcmp(actual, tc->expected) != 0)
                xp3TestFail("%s\n  expected: %s\n  actual:   %s", tc->expr,
                            tc->expected, actual);
            if (strcmp(log.log, tc->log) != 0)
                xp3TestFail("%s traced\n  expected: %s\n  actual:   %s",
                            tc->expr, tc->log, log.log);
        }
    }
    sctx->noOptimize = 0;
    xp3FreeStaticContext(sctx);
}

/* A call with constant arguments is not folded: the trace function
 * sees it on every evaluation */
static void
testTraceNotFolded(void) {
    xp3StaticContext *sctx = newContext(XP3_XPATH_31, NULL);
    xp3Expr *compiled = NULL;
    xp3TraceLog log;
    char actual[256];

    if (sctx == NULL) {
        check(0, "static context created");
        return;
    }
    check(isFolded(sctx, "trace(1, 'x')") == 0, "trace(1, 'x') is not folded");
    check(isFolded(sctx, "count(trace((1, 2), 'x')) + 1") == 0,
          "nor an expression around it");
    check(isFolded(sctx, "unordered((1, 2))") == 1, "unordered folds");

    compiled = xp3Compile(sctx, BAD_CAST "trace(1, 'x') + 1", NULL);
    if (compiled == NULL) {
        check(0, "compiled");
        goto done;
    }
    traceRun(compiled, 3, &log, actual, sizeof(actual));
    check(strcmp(actual, "integer:2") == 0, "the value is returned");
    check(log.calls == 3, "called once per evaluation");
    check(strcmp(log.log, "x=integer:1;x=integer:1;x=integer:1;") == 0,
          "with the value and the label each time");

done:
    xp3FreeExpr(compiled);
    xp3FreeStaticContext(sctx);
}

/* Without a trace function, and after setting it to NULL again, nothing
 * is called and the value is returned */
static void
testTraceFunctionUnset(void) {
    xp3StaticContext *sctx = newContext(XP3_XPATH_31, NULL);
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3Expr *compiled = NULL;
    xp3Sequence *result = NULL;
    xp3TraceLog log;
    char actual[256];

    memset(&log, 0, sizeof(log));
    if ((sctx == NULL) || (ctx == NULL)) {
        check(0, "contexts created");
        goto done;
    }
    check(xp3SetTraceFunc(NULL, traceCollect, &log) == -1,
          "xp3SetTraceFunc() without a context fails");
    compiled = xp3Compile(sctx, BAD_CAST "trace((1, 2), 'x')", NULL);
    if (compiled == NULL) {
        check(0, "compiled");
        goto done;
    }
    result = xp3Evaluate(compiled, ctx, NULL);
    describe(result, actual, sizeof(actual));
    check((result != NULL) && (strcmp(actual, "integer:1 integer:2") == 0),
          "without a trace function the value is returned");
    xp3FreeSequence(result);

    check(xp3SetTraceFunc(ctx, traceCollect, &log) == 0, "set");
    result = xp3Evaluate(compiled, ctx, NULL);
    xp3FreeSequence(result);
    check(log.calls == 1, "called once while set");
    check(xp3SetTraceFunc(ctx, NULL, NULL) == 0, "unset");
    result = xp3Evaluate(compiled, ctx, NULL);
    describe(result, actual, sizeof(actual));
    check((result != NULL) && (strcmp(actual, "integer:1 integer:2") == 0),
          "the value is returned after unsetting it");
    check(log.calls == 1, "not called after unsetting it");

done:
    xp3FreeSequence(result);
    xp3FreeExpr(compiled);
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(sctx);
}

static const xp3EvalCase traceLevelCases[] = {
    { "trace('x')", "error:XPST0017" },
    { "trace('x', 'label')", "string:x" }
};

static void
testTraceLevels(void) {
    CHECK_CASES(XP3_XPATH_20, NULL, NULL, traceLevelCases);
    CHECK_CASES(XP3_XPATH_30, NULL, NULL, traceLevelCases);
}

/*
 * The static base URI: xp3SetBaseURI() and fn:static-base-uri (F&O
 * 3.1, 15.9)
 */

/* The static base URI that an expression compiled with a context
 * returns, or "error:CODE" */
static void
staticBaseUri(const xp3StaticContext *sctx, char *out, size_t size) {
    xp3Where where = { NULL, NULL };

    where.other = xmlDocGetRootElement(otherDoc);
    run(sctx, &where, "static-base-uri()", out, size);
}

static void
testSetBaseURI(void) {
    static const char *const accepted[] = {
        "http://www.example.com/", "urn:x:y", "file:///tmp/a.xml",
        "mailto:a@example.com", "http://example.com/a#frag",
        "HTTP://EXAMPLE.COM/%41"
    };
    static const char *const rejected[] = {
        "", "relative/path", "/absolute/path", "#frag", "http://a b/",
        "http://example.com/\xff", ":no-scheme",
        /* An IRI that isn't a URI: libxml2 parses URIs only */
        "http://example.com/\xc3\xa9"
    };
    xp3StaticContext *sctx = xp3NewStaticContext();
    char actual[256];
    char expected[256];
    size_t i;

    if (sctx == NULL) {
        check(0, "static context created");
        return;
    }
    staticBaseUri(sctx, actual, sizeof(actual));
    check(strcmp(actual, "") == 0, "no static base URI by default");
    check(xp3SetBaseURI(NULL, BAD_CAST BASE) == -1, "no context");

    for (i = 0; i < sizeof(accepted) / sizeof(accepted[0]); i++) {
        if (xp3SetBaseURI(sctx, BAD_CAST accepted[i]) != 0) {
            xp3TestFail("xp3SetBaseURI(\"%s\") failed", accepted[i]);
            continue;
        }
        staticBaseUri(sctx, actual, sizeof(actual));
        snprintf(expected, sizeof(expected), "anyURI:%s", accepted[i]);
        if (strcmp(actual, expected) != 0)
            xp3TestFail("static-base-uri() after \"%s\" gave %s",
                        accepted[i], actual);
    }
    for (i = 0; i < sizeof(rejected) / sizeof(rejected[0]); i++) {
        if (xp3SetBaseURI(sctx, BAD_CAST rejected[i]) != -1)
            xp3TestFail("xp3SetBaseURI(\"%s\") succeeded", rejected[i]);
    }
    /* A rejected URI keeps the previous one */
    staticBaseUri(sctx, actual, sizeof(actual));
    snprintf(expected, sizeof(expected), "anyURI:%s",
             accepted[sizeof(accepted) / sizeof(accepted[0]) - 1]);
    check(strcmp(actual, expected) == 0, "rejecting keeps the previous URI");

    check(xp3SetBaseURI(sctx, NULL) == 0, "NULL unsets");
    staticBaseUri(sctx, actual, sizeof(actual));
    check(strcmp(actual, "") == 0, "no static base URI after unsetting");
    xp3FreeStaticContext(sctx);
}

/* The compiled expression keeps its own copy: it doesn't change with
 * the static context, and works after the context is freed */
static void
testBaseUriCopied(void) {
    xp3StaticContext *sctx = newContext(XP3_XPATH_31, BASE);
    xp3Expr *compiled = NULL;
    xp3Expr *without = NULL;
    xp3Sequence *result = NULL;
    char actual[512];

    if (sctx == NULL) {
        check(0, "static context created");
        return;
    }
    check(isFolded(sctx, "static-base-uri()") == 0,
          "static-base-uri() is not folded");
    check(isFolded(sctx, "resolve-uri('a')") == 0,
          "nor is resolve-uri#1");
    check(isFolded(sctx, "resolve-uri('a', 'http://example.com/')") == 1,
          "resolve-uri#2 folds");

    compiled = xp3Compile(sctx, BAD_CAST
                          "(static-base-uri(), resolve-uri('../x?y#z'))",
                          NULL);
    check(xp3SetBaseURI(sctx, BAD_CAST "urn:changed") == 0, "changed");
    xp3FreeStaticContext(sctx);
    if (compiled == NULL) {
        check(0, "compiled");
        goto done;
    }
    result = xp3Evaluate(compiled, NULL, NULL);
    describe(result, actual, sizeof(actual));
    check((result != NULL) &&
          (strcmp(actual, "anyURI:" BASE " anyURI:http://www.example.com/"
                  "x?y#z") == 0),
          "the expression keeps the base URI it was compiled with");

    sctx = xp3NewStaticContext();
    if (sctx == NULL) {
        check(0, "static context created");
        goto done;
    }
    without = xp3Compile(sctx, BAD_CAST "static-base-uri()", NULL);
    check((without != NULL) && (without->baseUri == NULL),
          "without a static base URI, the expression keeps none");
    xp3FreeStaticContext(sctx);

done:
    xp3FreeSequence(result);
    xp3FreeExpr(compiled);
    xp3FreeExpr(without);
}

/*
 * fn:resolve-uri (F&O 3.1, 6.1)
 */

/* The examples of RFC 3986, 5.4, with the base URI http://a/b/c/d;p?q.
 * Where libxml2 gives another result, both are accepted: libxml2 keeps
 * ".." segments above the root, and leaves dot segments in a reference
 * that starts with "/" (doc/DESIGN.md 6.3). */
typedef struct {
    const char *reference;
    const char *rfc;
    const char *libxml2;        /* NULL if libxml2 gives the RFC's */
} xp3RfcExample;

static const xp3RfcExample rfcExamples[] = {
    /* 5.4.1, normal examples */
    { "g:h", "g:h", NULL },
    { "g", "http://a/b/c/g", NULL },
    { "./g", "http://a/b/c/g", NULL },
    { "g/", "http://a/b/c/g/", NULL },
    { "/g", "http://a/g", NULL },
    { "//g", "http://g", NULL },
    { "?y", "http://a/b/c/d;p?y", NULL },
    { "g?y", "http://a/b/c/g?y", NULL },
    { "#s", "http://a/b/c/d;p?q#s", NULL },
    { "g#s", "http://a/b/c/g#s", NULL },
    { "g?y#s", "http://a/b/c/g?y#s", NULL },
    { ";x", "http://a/b/c/;x", NULL },
    { "g;x", "http://a/b/c/g;x", NULL },
    { "g;x?y#s", "http://a/b/c/g;x?y#s", NULL },
    { "", "http://a/b/c/d;p?q", NULL },
    { ".", "http://a/b/c/", NULL },
    { "./", "http://a/b/c/", NULL },
    { "..", "http://a/b/", NULL },
    { "../", "http://a/b/", NULL },
    { "../g", "http://a/b/g", NULL },
    { "../..", "http://a/", NULL },
    { "../../", "http://a/", NULL },
    { "../../g", "http://a/g", NULL },
    /* 5.4.2, abnormal examples */
    { "../../../g", "http://a/g", "http://a/../g" },
    { "../../../../g", "http://a/g", "http://a/../g" },
    { "/./g", "http://a/g", "http://a/./g" },
    { "/../g", "http://a/g", "http://a/../g" },
    { "g.", "http://a/b/c/g.", NULL },
    { ".g", "http://a/b/c/.g", NULL },
    { "g..", "http://a/b/c/g..", NULL },
    { "..g", "http://a/b/c/..g", NULL },
    { "./../g", "http://a/b/g", NULL },
    { "./g/.", "http://a/b/c/g/", NULL },
    { "g/./h", "http://a/b/c/g/h", NULL },
    { "g/../h", "http://a/b/c/h", NULL },
    { "g;x=1/./y", "http://a/b/c/g;x=1/y", NULL },
    { "g;x=1/../y", "http://a/b/c/y", NULL },
    { "g?y/./x", "http://a/b/c/g?y/./x", NULL },
    { "g?y/../x", "http://a/b/c/g?y/../x", NULL },
    { "g#s/./x", "http://a/b/c/g#s/./x", NULL },
    { "g#s/../x", "http://a/b/c/g#s/../x", NULL },
    /* The strict parser of 5.4.2: a scheme makes it absolute */
    { "http:g", "http:g", NULL }
};

static void
testRfcExamples(void) {
    xp3StaticContext *sctx = newContext(XP3_XPATH_31, "http://a/b/c/d;p?q");
    xp3Where where = { NULL, NULL };
    size_t i;

    if (sctx == NULL) {
        check(0, "static context created");
        return;
    }
    where.other = xmlDocGetRootElement(otherDoc);
    for (i = 0; i < sizeof(rfcExamples) / sizeof(rfcExamples[0]); i++) {
        const xp3RfcExample *ex = &rfcExamples[i];
        const char *libxml2Result = ex->rfc;
        char expr[128];
        char rfc[128];
        char libxml2[128];
        char one[256];
        char two[256];
        int arity;

        if (ex->libxml2 != NULL)
            libxml2Result = ex->libxml2;
        snprintf(rfc, sizeof(rfc), "anyURI:%s", ex->rfc);
        snprintf(libxml2, sizeof(libxml2), "anyURI:%s", libxml2Result);
        for (arity = 1; arity <= 2; arity++) {
            if (arity == 1)
                snprintf(expr, sizeof(expr), "resolve-uri('%s')",
                         ex->reference);
            else
                snprintf(expr, sizeof(expr),
                         "resolve-uri('%s', 'http://a/b/c/d;p?q')",
                         ex->reference);
            run(sctx, &where, expr, one, sizeof(one));
            sctx->noOptimize = 1;
            run(sctx, &where, expr, two, sizeof(two));
            sctx->noOptimize = 0;
            if ((strcmp(one, rfc) != 0) && (strcmp(one, libxml2) != 0))
                xp3TestFail("%s\n  RFC 3986: %s\n  actual:   %s", expr, rfc,
                            one);
            if (strcmp(one, two) != 0)
                xp3TestFail("%s gives %s optimized, %s without", expr, one,
                            two);
        }
    }
    xp3FreeStaticContext(sctx);
}

static const xp3EvalCase resolveCases[] = {
    { "resolve-uri('b/c.xml', 'http://example.com/a/')",
      "anyURI:http://example.com/a/b/c.xml" },
    { "resolve-uri('c.xml')", "anyURI:http://www.example.com/dir/c.xml" },
    { "resolve-uri('/c.xml')", "anyURI:http://www.example.com/c.xml" },
    { "resolve-uri('')", "anyURI:" BASE },
    { "resolve-uri('b', 'http://example.com/a?q=1')",
      "anyURI:http://example.com/b" },
    { "resolve-uri('%C3%A0.html', 'http://example.com/%C3%A7.html')",
      "anyURI:http://example.com/%C3%A0.html" },
    { "resolve-uri('x', 'file:///tmp/y.xml')", "anyURI:file:///tmp/x" },
    { "resolve-uri('a', 'http://example.com/') instance of xs:anyURI",
      "boolean:true" },
    /* The empty sequence comes first, then an absolute reference */
    { "resolve-uri(())", "" },
    { "resolve-uri((), 'not a base')", "" },
    { "resolve-uri('urn:isbn:0', 'http://example.com/')",
      "anyURI:urn:isbn:0" },
    { "resolve-uri('http://example.com/a', 'b.html')",
      "anyURI:http://example.com/a" },
    { "resolve-uri('HTTP://Example.COM', '')", "anyURI:HTTP://Example.COM" },
    /* libxml2 decodes the server and writes it back as it is, on every
     * version, also where that changes what the result means */
    { "resolve-uri('//h%2Fx/p', 'http://h/a')", "anyURI:http://h/x/p" },
    { "resolve-uri('//%5B/x', 'http://example.com/a')",
      "anyURI:http://[/x" },
    { "resolve-uri('//h%3A80/p', 'http://h/a')", "anyURI:http://h:80/p" },
    { "resolve-uri('//u%40h/p', 'http://h/a')", "anyURI:http://u@h/p" },
    { "resolve-uri('//h%3Fq/p', 'http://h/a')", "anyURI:http://h?q/p" },
    { "resolve-uri('//h%23f/p', 'http://h/a')", "anyURI:http://h#f/p" },
    { "resolve-uri('//h%25/p', 'http://h/a')", "anyURI:http://h%/p" },
    { "resolve-uri('//h%20/p', 'http://h/a')", "anyURI:http://h /p" },
    { "resolve-uri('//u@h%2F/p?q#f', 'http://h/a')",
      "anyURI:http://u@h//p?q#f" },
    { "resolve-uri('b', 'http://h%2F/a')", "anyURI:http://h//b" },
    { "resolve-uri('b?q', 'http://u@h%3Fz/a')",
      "anyURI:http://u@h?z/b?q" },
    /* FORG0002 for a reference or a base that isn't suitable */
    { "resolve-uri(':', 'http://example.com/')", "error:FORG0002" },
    { "resolve-uri('a b', 'http://example.com/')", "error:FORG0002" },
    { "resolve-uri('a%zz', 'http://example.com/')", "error:FORG0002" },
    { "resolve-uri('a', 'http:%%')", "error:FORG0002" },
    { "resolve-uri('a', 'b.html')", "error:FORG0002" },
    { "resolve-uri('a', '')", "error:FORG0002" },
    { "resolve-uri('a', 'http://example.com/a.html#frag')",
      "error:FORG0002" },
    { "resolve-uri('a', 'urn:isbn:0')", "error:FORG0002" },
    { "resolve-uri('a', 'mailto:a@example.com')", "error:FORG0002" },
    /* An IRI that isn't a URI: libxml2 parses URIs only */
    { "resolve-uri('\xc3\xa9', 'http://example.com/')", "error:FORG0002" },
    { "resolve-uri(1, 'http://example.com/')", "error:XPTY0004" },
    { "resolve-uri('a', ())", "error:XPTY0004" }
};

/* Without a static base URI */
static const xp3EvalCase resolveNoBaseCases[] = {
    { "resolve-uri('a')", "error:FONS0005" },
    { "resolve-uri('')", "error:FONS0005" },
    { "resolve-uri(':')", "error:FORG0002" },
    { "resolve-uri(())", "" },
    { "resolve-uri('http://example.com/a')",
      "anyURI:http://example.com/a" },
    { "static-base-uri()", "" },
    { "compare('a', 'b', 'collation/codepoint')", "error:FOCH0002" }
};

/* A static base URI that resolve-uri#1 can't use */
static const xp3EvalCase resolveBadBaseCases[] = {
    { "static-base-uri()", "anyURI:urn:x:y" },
    { "resolve-uri('a')", "error:FORG0002" },
    { "resolve-uri('urn:z')", "anyURI:urn:z" }
};

/* Relative collation URIs resolve against the static base URI (F&O 3.1,
 * 5.3.5) */
static const xp3EvalCase collationCases[] = {
    { "compare('a', 'B', 'collation/codepoint')", "integer:1" },
    { "compare('a', 'B', 'collation/html-ascii-case-insensitive')",
      "integer:-1" },
    { "compare('a', 'b', 'collation/unknown')", "error:FOCH0002" },
    { "substring-after('banana', 'a', 'collation/codepoint')",
      "string:nana" }
};

static void
testResolveUri(void) {
    CHECK_CASES(XP3_XPATH_31, BASE, NULL, resolveCases);
    CHECK_CASES(XP3_XPATH_20, BASE, NULL, resolveCases);
    CHECK_CASES(XP3_XPATH_31, NULL, NULL, resolveNoBaseCases);
    CHECK_CASES(XP3_XPATH_31, "urn:x:y", NULL, resolveBadBaseCases);
    CHECK_CASES(XP3_XPATH_31, "http://www.w3.org/2005/xpath-functions/",
                NULL, collationCases);
}

/*
 * fn:id, fn:element-with-id and fn:idref (F&O 3.1, 14.5.1 to 14.5.3)
 */

static const xp3EvalCase dtdIdCases[] = {
    { "id('a') ! string(@n)", "string:1" },
    /* In document order, without duplicates */
    { "id('b a') ! string(@n)", "string:1 string:2" },
    { "id(('c', 'a b', 'a')) ! string(@n)", "string:1 string:2 string:3" },
    { "id('  b\n\ta  ') ! string(@n)", "string:1 string:2" },
    /* The parser normalized the ID ' c ' */
    { "id('c') ! string(@n)", "string:3" },
    { "id(' c ') ! string(@n)", "string:3" },
    /* xml:id, and an ID with a prefix */
    { "id('d') ! name()", "string:x" },
    { "id('f') ! name()", "string:p:e" },
    { "id('f') ! string(@n)", "string:6" },
    /* Tokens that aren't NCNames, and missing IDs, are skipped */
    { "id('1x a:b a') ! string(@n)", "string:1" },
    { "id('zz')", "" },
    { "id(())", "" },
    { "id('')", "" },
    { "id('n')", "" },
    /* fn:element-with-id is the same without schema types */
    { "element-with-id('b a') ! string(@n)", "string:1 string:2" },
    { "element-with-id('d', e[1]) ! name()", "string:x" },
    /* #2: the document of the node */
    { "id('a', e[3]) ! string(@n)", "string:1" },
    { "id('a', e[3]/@n) ! string(@n)", "string:1" },
    { "id('a', /) ! string(@n)", "string:1" },
    { "e[2]/id('a') ! string(@n)", "string:1" },
    { "id('a', $other) ! string(@n)", "string:other" },
    /* Two documents, in one expression */
    { "for $node in ($other, .) return id('a', $node) ! string(@n)",
      "string:other string:1" },
    { "count(id('a') | id('a', $other))", "integer:2" },
    { "id(1)", "error:XPTY0004" },
    { "id('a', 1)", "error:XPTY0004" },
    { "id('a', ())", "error:XPTY0004" },
    { "1 ! id('a')", "error:XPTY0004" },
    { "1 ! element-with-id('a')", "error:XPTY0004" },

    { "idref('a') ! concat(../@n, ':', name())",
      "string:2:ref string:3:refs string:4:refs string:6:p:ref" },
    { "idref(('c', 'a', 'c')) ! concat(../@n, ':', name())",
      "string:2:ref string:3:refs string:4:ref string:4:refs "
      "string:6:p:ref" },
    { "idref('d') ! concat(../@n, ':', name())", "string:8:refs" },
    { "idref('b', $other)", "" },
    { "idref('b') ! string(.)", "string:a b" },
    /* Each argument is one ID: never a list, never padded */
    { "idref('a b')", "" },
    { "idref(' a')", "" },
    { "idref('zz')", "" },
    { "idref(())", "" },
    { "idref('a', e[1]) ! concat(../@n, ':', name())",
      "string:2:ref string:3:refs string:4:refs string:6:p:ref" },
    { "idref(1)", "error:XPTY0004" },
    { "1 ! idref('a')", "error:XPTY0004" }
};

static const xp3EvalCase noFocusCases[] = {
    { "id('a')", "error:XPDY0002" },
    { "element-with-id('a')", "error:XPDY0002" },
    { "idref('a')", "error:XPDY0002" }
};

/* The examples of 14.5.1 and 14.5.2: without schema validation, empnr
 * has no is-id property */
static const xp3EvalCase xmlIdCases[] = {
    { "id('ID21256')/name()", "string:employee" },
    { "id('E21256')/name()", "" },
    { "element-with-id('ID21256')/name()", "string:employee" },
    { "element-with-id('E21256')/name()", "" },
    /* No DTD, so nothing is an IDREF */
    { "idref('ID21256')", "" }
};

/* The examples of 14.5.3, with the references as IDREF attributes */
static const xp3EvalCase idrefExampleCases[] = {
    { "(element-with-id('ID21256')/@xml:id => idref())"
      "/ancestor::employee/last => string()", "string:Brown" },
    { "(element-with-id('ID30561')/@xml:id => idref())"
      "/ancestor::employee/last => string()", "string:Singh" }
};

/* The parser keeps the first of an ID that is there twice; IDs that
 * aren't there give nothing */
static const xp3EvalCase duplicateCases[] = {
    { "id('a') ! string(@n)", "string:1" },
    { "id('b') ! string(@n)", "string:3" },
    { "id('a b missing') ! string(@n)", "string:1 string:3" },
    { "id('missing')", "" }
};

/* Without a DTD, id is a plain attribute, but xml:id is still an ID */
static const xp3EvalCase plainCases[] = {
    { "id('a')", "" },
    { "id('b') ! string(@n)", "string:2" },
    { "idref('a')", "" },
    { "idref('b')", "" }
};

/* At 2.0, without the simple map operator */
static const xp3EvalCase level20IdCases[] = {
    { "for $e in id('b a') return string($e/@n)", "string:1 string:2" },
    { "for $e in element-with-id('d f') return name($e)",
      "string:x string:p:e" },
    { "for $a in idref('a') return name($a)",
      "string:ref string:refs string:refs string:p:ref" },
    { "count(id('a', $other))", "integer:1" }
};

static void
testIds(void) {
    CHECK_CASES(XP3_XPATH_31, NULL, dtdDoc, dtdIdCases);
    CHECK_CASES(XP3_XPATH_20, NULL, dtdDoc, level20IdCases);
    CHECK_CASES(XP3_XPATH_31, NULL, NULL, noFocusCases);
    CHECK_CASES(XP3_XPATH_31, NULL, xmlIdDoc, xmlIdCases);
    CHECK_CASES(XP3_XPATH_31, NULL, idrefDoc, idrefExampleCases);
    CHECK_CASES(XP3_XPATH_31, NULL, duplicateDoc, duplicateCases);
    CHECK_CASES(XP3_XPATH_31, NULL, plainDoc, plainCases);
}

/* Evaluate with a node bound to $other and no context node */
static void
checkWithNode(xmlNodePtr node, const char *expr, const char *expected) {
    xp3StaticContext *sctx = newContext(XP3_XPATH_31, NULL);
    xp3Where where;

    if (sctx == NULL) {
        check(0, "static context created");
        return;
    }
    where.node = NULL;
    where.other = node;
    checkEval(sctx, &where, expr, expected);
    xp3FreeStaticContext(sctx);
}

/* A tree whose root is not a document node: FODC0001 */
static void
testNoDocumentNode(void) {
    xmlNodePtr loose = xmlNewDocNode(dtdDoc, NULL, BAD_CAST "e", NULL);
    xmlNodePtr child;

    if (loose == NULL) {
        check(0, "element created");
        return;
    }
    child = xmlNewChild(loose, NULL, BAD_CAST "e", NULL);
    if ((child == NULL) ||
        (xmlNewProp(child, BAD_CAST "id", BAD_CAST "loose") == NULL)) {
        check(0, "child created");
        xmlFreeNode(loose);
        return;
    }
    checkWithNode(loose, "id('a', $other)", "error:FODC0001");
    checkWithNode(child, "id('loose', $other)", "error:FODC0001");
    checkWithNode(child, "element-with-id('a', $other)", "error:FODC0001");
    checkWithNode(child, "idref('a', $other)", "error:FODC0001");
    checkWithNode(child, "$other/id('a')", "error:FODC0001");
    checkWithNode(child, "$other/@id/idref('a')", "error:FODC0001");
    xmlFreeNode(loose);
}

/*
 * A document built with the tree API: libxml2 registers an xml:id set
 * with xmlNewNsProp() on an element in the document, and an element
 * unlinked from the tree is not found any more, although libxml2's
 * table may still point to it.
 */
static void
testTreeApiDocument(void) {
    xmlDocPtr doc = xmlNewDoc(BAD_CAST "1.0");
    xmlNodePtr root = NULL;
    xmlNodePtr first = NULL;
    xmlNodePtr second = NULL;
    xmlNsPtr xmlNs = NULL;

    if (doc != NULL)
        root = xmlNewDocNode(doc, NULL, BAD_CAST "r", NULL);
    if (root != NULL) {
        xmlDocSetRootElement(doc, root);
        xmlNs = xmlSearchNs(doc, root, BAD_CAST "xml");
        first = xmlNewChild(root, NULL, BAD_CAST "first", NULL);
        second = xmlNewChild(root, NULL, BAD_CAST "second", NULL);
    }
    if ((xmlNs == NULL) || (first == NULL) || (second == NULL) ||
        (xmlNewNsProp(first, xmlNs, BAD_CAST "id", BAD_CAST "one") == NULL) ||
        (xmlNewNsProp(second, xmlNs, BAD_CAST "id",
                      BAD_CAST "two") == NULL)) {
        check(0, "document built");
        xmlFreeDoc(doc);
        return;
    }
    checkWithNode(root, "id('one two', $other) ! name()",
                  "string:first string:second");
    xmlUnlinkNode(second);
    checkWithNode(root, "id('one two', $other) ! name()", "string:first");
    xmlFreeNode(second);
    xmlFreeDoc(doc);
}

/*
 * Allocation failures
 */

/* Every function, not folded, so that the evaluation does the work */
static const char xp3AllocExpr[] =
    "string-join(("
    "id('b a') ! string(@n), "
    "element-with-id('d') ! name(), "
    "idref(('a', 'c')) ! name(), "
    "string(nilled(e[1])), "
    "string(count(unordered(e))), "
    "string(trace(1, 'x')), "
    "static-base-uri(), "
    "resolve-uri('x'), "
    "resolve-uri('../y', 'http://example.com/a/b'), "
    "string(compare('a', 'b', 'collation/codepoint'))"
    "), ' ')";

#define FN_BASE "http://www.w3.org/2005/xpath-functions/"

static const char xp3AllocExpected[] =
    "string:1 2 x ref refs ref refs p:ref false 5 1 "
    FN_BASE " " FN_BASE "x http://example.com/y -1";

static void
testAllocationFailures(void) {
    xp3StaticContext *sctx = newContext(XP3_XPATH_31, FN_BASE);
    xp3Where where;
    char actual[1024];
    int i;

    if (sctx == NULL) {
        check(0, "static context created");
        return;
    }
    where.node = xmlDocGetRootElement(dtdDoc);
    where.other = xmlDocGetRootElement(otherDoc);
    sctx->noOptimize = 1;
    run(sctx, &where, xp3AllocExpr, actual, sizeof(actual));
    if (strcmp(actual, xp3AllocExpected) != 0) {
        xp3TestFail("the expression gave %s", actual);
        goto done;
    }

    if (!xp3TestAllocInstall()) {
        xp3TestSkip("this libxml2 ignores xmlMemSetup()");
        xp3TestAllocRestore();
        goto done;
    }
    for (i = 0; i < 5000; i++) {
        xp3TestAllocFailAt(i);
        run(sctx, &where, xp3AllocExpr, actual, sizeof(actual));
        if (!xp3TestAllocFailed()) {
            xp3TestAllocFailAt(-1);
            check(strcmp(actual, xp3AllocExpected) == 0,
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

/* xp3SetBaseURI() fails cleanly and keeps the previous URI */
static void
testSetBaseURIAllocationFailures(void) {
    xp3StaticContext *sctx = xp3NewStaticContext();
    char actual[256];
    int i;

    if (sctx == NULL) {
        check(0, "static context created");
        return;
    }
    if (!xp3TestAllocInstall()) {
        xp3TestSkip("this libxml2 ignores xmlMemSetup()");
        xp3TestAllocRestore();
        xp3FreeStaticContext(sctx);
        return;
    }
    for (i = 0; i < 100; i++) {
        int ret;

        xp3SetBaseURI(sctx, BAD_CAST "urn:previous");
        xp3TestAllocFailAt(i);
        ret = xp3SetBaseURI(sctx, BAD_CAST BASE);
        if (!xp3TestAllocFailed()) {
            xp3TestAllocFailAt(-1);
            check(ret == 0, "xp3SetBaseURI() succeeds without failures");
            break;
        }
        xp3TestAllocFailAt(-1);
        staticBaseUri(sctx, actual, sizeof(actual));
        if ((ret != -1) || (strcmp(actual, "anyURI:urn:previous") != 0)) {
            xp3TestFail("allocation failure %d gave %d, %s", i, ret,
                        actual);
            break;
        }
    }
    check((i > 0) && (i < 100), "allocation failure points exercised");
    xp3TestAllocRestore();
    xp3FreeStaticContext(sctx);
}

/* Parse a document, quietly for the one with duplicate IDs */
static xmlDocPtr
parseDoc(const char *xml, const char *url) {
    return(xmlReadMemory(xml, (int) strlen(xml), url, NULL,
                         XML_PARSE_NOERROR | XML_PARSE_NOWARNING));
}

int
main(void) {
    xmlInitParser();
    dtdDoc = parseDoc(xp3DtdDoc, "dtd.xml");
    xmlIdDoc = parseDoc(xp3XmlIdDoc, "xmlid.xml");
    idrefDoc = parseDoc(xp3IdrefDoc, "idref.xml");
    duplicateDoc = parseDoc(xp3DuplicateDoc, "duplicate.xml");
    plainDoc = parseDoc(xp3PlainDoc, "plain.xml");
    otherDoc = parseDoc(xp3OtherDoc, "other.xml");
    if ((dtdDoc == NULL) || (xmlIdDoc == NULL) || (idrefDoc == NULL) ||
        (duplicateDoc == NULL) || (plainDoc == NULL) || (otherDoc == NULL)) {
        xp3TestFail("documents parsed");
    } else {
        XP3_TEST_RUN(testUnorderedAndNilled);
        XP3_TEST_RUN(testNilledLevels);
        XP3_TEST_RUN(testTrace);
        XP3_TEST_RUN(testTraceNotFolded);
        XP3_TEST_RUN(testTraceFunctionUnset);
        XP3_TEST_RUN(testTraceLevels);
        XP3_TEST_RUN(testSetBaseURI);
        XP3_TEST_RUN(testBaseUriCopied);
        XP3_TEST_RUN(testRfcExamples);
        XP3_TEST_RUN(testResolveUri);
        XP3_TEST_RUN(testIds);
        XP3_TEST_RUN(testNoDocumentNode);
        XP3_TEST_RUN(testTreeApiDocument);
        XP3_TEST_RUN(testAllocationFailures);
        XP3_TEST_RUN(testSetBaseURIAllocationFailures);
    }
    xmlFreeDoc(dtdDoc);
    xmlFreeDoc(xmlIdDoc);
    xmlFreeDoc(idrefDoc);
    xmlFreeDoc(duplicateDoc);
    xmlFreeDoc(plainDoc);
    xmlFreeDoc(otherDoc);
    return(xp3TestDone());
}
