/*
 * testthreads.c: several threads evaluating one compiled expression
 *
 * A compiled expression is never written after compiling, so threads
 * may evaluate it at once, each with a dynamic context and sequences of
 * its own, which are counted without locks (doc/DESIGN.md 6.2). Folded
 * constants make that worth testing: they are shared by every
 * evaluation, and their counts must never change. A second expression
 * calls extension functions: one deterministic and folded, one called
 * on every evaluation with the user data of the thread's dynamic
 * context. A third calls the regular expression functions on the
 * document, in loops that reuse each compiled pattern, which every
 * evaluation keeps in a cache of its own. A fourth reads the system
 * clock and the local offset, which every evaluation does once for
 * itself, through current-dateTime() and the forms of
 * adjust-*-to-timezone that use the implicit timezone. A fifth casts
 * attribute values to xs:QName, with the namespaces that the
 * expression keeps from its static context, which is freed before the
 * threads start. A sixth reads the static base URI, which the
 * expression keeps in the same way, and finds an element by its xml:id
 * in libxml2's ID table of the shared document. A seventh reads
 * documents through fn:doc, from a resolver that each thread sets on
 * its own dynamic context, which serves shared documents and counts
 * its calls in the thread's state. The test checks every result; under
 * ThreadSanitizer (the clang:tsan CI job) it also checks that no two
 * threads write the same memory.
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <pthread.h>
#include <stdio.h>
#include <string.h>

#include <libxml/parser.h>
#include <libxml/tree.h>
#include <libxml/xmlmemory.h>

#include <libxpath3/xpath3.h>

#include "testtap.h"

#define XP3_THREADS 8
#define XP3_EVALUATIONS 300

/* 0.1e0 cast as xs:decimal */
#define XP3_EXACT_TENTH \
    "0.1000000000000000055511151231257827021181583404541015625"

static const char xp3ThreadDoc[] =
    "<r><a id='i1'>one</a><a id='i2'><b>two</b><b>three</b></a>"
    "<c xml:id='x1'>4.5</c></r>";

/* Constants (folded arithmetic, casts, ranges, a pruned branch) next
 * to paths and variables that are evaluated each time */
static const char xp3ThreadExpr[] =
    "for $i in 1 to 6 return ((1, 'a', 2.5)[($i mod 3) + 1], $i * 2.5, "
    "if (1) then 'yes' else 'no', 0.1e0 cast as xs:decimal, "
    "(1 to 5)[. > 3], //a[@id = 'i2']/b, $v, c + 1)";

/* Extension calls: ex:tag on every evaluation, ex:twice(21) folded */
static const char xp3ThreadExtExpr[] =
    "(for $i in 1 to 3 return ex:tag(string($i)), ex:twice(21))";

/* Regular expressions on the document, evaluated each time: a pattern
 * used in a loop, flags, a back-reference and tokens */
static const char xp3ThreadRegexExpr[] =
    "(for $b in //b return replace($b, '(t)(h)?', '[$2$1]'), "
    "for $a in //a return matches($a, '^O', 'i'), "
    "matches(//c, '^(\\d)\\.\\1?5$'), tokenize(string(/r), 'e+'))";

static const char xp3ThreadRegexExpected[] =
    "[t]wo [ht]ree true false true on twothr 4.5";

/* The system clock, read once per evaluation: every call agrees with
 * the others, and #1 of adjust-*-to-timezone with the implicit
 * timezone */
static const char xp3ThreadClockExpr[] =
    "let $now := current-dateTime() return ("
    "timezone-from-dateTime($now) eq implicit-timezone(), "
    "adjust-dateTime-to-timezone(xs:dateTime('2026-01-01T00:00:00Z')) eq "
    "xs:dateTime('2026-01-01T00:00:00Z'), "
    "adjust-date-to-timezone(xs:date('2026-01-01')) eq "
    "adjust-date-to-timezone(xs:date('2026-01-01'), implicit-timezone()), "
    "adjust-time-to-timezone(xs:time('12:00:00')) eq "
    "adjust-time-to-timezone(xs:time('12:00:00'), implicit-timezone()), "
    "current-dateTime() eq $now, current-date() eq xs:date($now), "
    "current-time() eq xs:time($now))";

static const char xp3ThreadClockExpected[] =
    "true true true true true true true";

/* Casts to xs:QName at run time, and an untyped value compared with a
 * QName, which is cast too */
static const char xp3ThreadQNameExpr[] =
    "(for $a in //a return namespace-uri-from-QName("
    "xs:QName('ex:' || $a/@id)), "
    "xs:QName(string(//a[1]/@id)) eq QName('', 'i1'), "
    "//a/@id = xs:QName('i2'))";

static const char xp3ThreadQNameExpected[] =
    "urn:example urn:example true true";

/* The static base URI the expression keeps, and an element found by
 * its ID */
static const char xp3ThreadIdExpr[] =
    "(static-base-uri(), resolve-uri('d/e'), id('x1') ! string(), "
    "id('i1 x1', /r/a[2]) ! name())";

static const char xp3ThreadIdExpected[] =
    "http://example.com/base/ http://example.com/base/d/e 4.5 c";

/* A second shared document, for fn:doc */
static const char xp3ThreadOtherDoc[] = "<p><o>x</o><o>y</o></p>";

/* Documents from the resolver: three URIs per evaluation, one without
 * a document, and the shared document of the context node */
static const char xp3ThreadDocExpr[] =
    "(doc('other.xml')//o ! string(), "
    "doc('other.xml') is doc('http://example.com/base/other.xml'), "
    "doc-available('none.xml'), count(doc('threads.xml')//a | //a), "
    "doc('threads.xml') is root())";

static const char xp3ThreadDocExpected[] = "x y true false 2 true";

/* fn:format-number with a named format, its prefix resolved and the
 * name and value known only from the document */
static const char xp3ThreadFormatExpr[] =
    "(format-number(number(//c) * 1000, '#.##0,00', 'ex:' || name(/r)), "
    "format-number(-number(//c), '0.0', string(//a[1]/@id)), "
    "format-number(xs:decimal(//c), '0,0e0', 'Q{urn:example}r'))";

static const char xp3ThreadFormatExpected[] = "4.500,00 [4.5 4,5e0";

static const xp3DecimalFormatSetting xp3ThreadFormat[] = {
    { XP3_DECIMAL_FORMAT_DECIMAL_SEPARATOR, BAD_CAST "," },
    { XP3_DECIMAL_FORMAT_GROUPING_SEPARATOR, BAD_CAST "." }
};

static const xp3DecimalFormatSetting xp3ThreadBrackets[] = {
    { XP3_DECIMAL_FORMAT_MINUS_SIGN, BAD_CAST "[" }
};

/* The URIs the resolver is asked for in each evaluation */
#define XP3_THREAD_DOC_URIS 3

static xmlDocPtr threadDoc;
static xmlDocPtr threadOtherDoc;
static xp3Expr *threadExpr;
static xp3Expr *threadExtExpr;
static xp3Expr *threadRegexExpr;
static xp3Expr *threadClockExpr;
static xp3Expr *threadQNameExpr;
static xp3Expr *threadIdExpr;
static xp3Expr *threadDocExpr;
static xp3Expr *threadFormatExpr;
static char expected[4096];

/* What one thread evaluates with and finds */
typedef struct {
    char label[16];             /* the user data of its dynamic context */
    int mismatches;
    int resolverCalls;          /* of the resolver of its context */
} xp3ThreadState;

/* The resolver of a thread: the two shared documents, by URIs relative
 * to the static base URI */
static xmlDocPtr
threadResolve(const xmlChar *uri, void *userData) {
    xp3ThreadState *state = userData;

    state->resolverCalls++;
    if (xmlStrEqual(uri, BAD_CAST "http://example.com/base/other.xml"))
        return(threadOtherDoc);
    if (xmlStrEqual(uri, BAD_CAST "http://example.com/base/threads.xml"))
        return(threadDoc);
    return(NULL);
}

/* "registration:evaluation:argument", from the two user data */
static xp3Sequence *
threadTag(xp3FunctionCall *call, xp3Sequence **args, int count,
          void *userData) {
    const char *label = xp3FunctionUserData(call);
    xmlChar *arg = xp3SequenceStringValue(args[0], 0);
    const xmlChar *strs[1];
    char out[64];

    (void) count;
    if (arg == NULL)
        return(NULL);
    snprintf(out, sizeof(out), "%s:%s:%s", (const char *) userData,
             (label != NULL) ? label : "none", (const char *) arg);
    xmlFree(arg);
    strs[0] = BAD_CAST out;
    return(xp3NewStringSequence(strs, 1));
}

static xp3Sequence *
threadTwice(xp3FunctionCall *call, xp3Sequence **args, int count,
            void *userData) {
    int64_t value;

    (void) call;
    (void) count;
    (void) userData;
    if (xp3SequenceInteger(args[0], 0, &value) != 0)
        return(NULL);
    value *= 2;
    return(xp3NewIntegerSequence(&value, 1));
}

/* The string values of a result, separated by spaces */
static void
describe(const xp3Sequence *seq, char *out, size_t size) {
    size_t used = 0;
    size_t i;

    out[0] = 0;
    for (i = 0; i < xp3SequenceLength(seq); i++) {
        xmlChar *str = xp3SequenceStringValue(seq, i);
        int written = snprintf(out + used, size - used, "%s%s",
                               (i > 0) ? " " : "",
                               (str != NULL) ? (const char *) str : "?");

        xmlFree(str);
        if ((written < 0) || ((size_t) written >= size - used))
            return;
        used += (size_t) written;
    }
}

/* A dynamic context with the context node and $v, all of its own */
static xp3DynamicContext *
newThreadContext(void) {
    const xmlChar *text = BAD_CAST "shared";
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3Sequence *value = xp3NewStringSequence(&text, 1);
    int ok = (ctx != NULL) && (value != NULL) &&
             (xp3SetContextNode(ctx, xmlDocGetRootElement(threadDoc)) == 0) &&
             (xp3BindVariable(ctx, NULL, BAD_CAST "v", value) == 0);

    xp3FreeSequence(value);
    if (!ok) {
        xp3FreeDynamicContext(ctx);
        return(NULL);
    }
    return(ctx);
}

/* One thread: the shared expressions and document, its own context */
static void *
evaluateMany(void *arg) {
    xp3ThreadState *state = arg;
    xp3DynamicContext *ctx = newThreadContext();
    char extExpected[128];
    char actual[4096];
    int i;

    if ((ctx == NULL) ||
        (xp3SetDynamicContextUserData(ctx, state->label) < 0) ||
        (xp3SetDocumentResolver(ctx, threadResolve, state) < 0)) {
        state->mismatches++;
        xp3FreeDynamicContext(ctx);
        return(NULL);
    }
    snprintf(extExpected, sizeof(extExpected),
             "shared:%s:1 shared:%s:2 shared:%s:3 42", state->label,
             state->label, state->label);
    for (i = 0; i < XP3_EVALUATIONS; i++) {
        xp3Sequence *result = xp3Evaluate(threadExpr, ctx, NULL);

        describe(result, actual, sizeof(actual));
        if ((result == NULL) || (strcmp(actual, expected) != 0))
            state->mismatches++;
        xp3FreeSequence(result);

        result = xp3Evaluate(threadExtExpr, ctx, NULL);
        describe(result, actual, sizeof(actual));
        if ((result == NULL) || (strcmp(actual, extExpected) != 0))
            state->mismatches++;
        xp3FreeSequence(result);

        result = xp3Evaluate(threadRegexExpr, ctx, NULL);
        describe(result, actual, sizeof(actual));
        if ((result == NULL) ||
            (strcmp(actual, xp3ThreadRegexExpected) != 0))
            state->mismatches++;
        xp3FreeSequence(result);

        result = xp3Evaluate(threadClockExpr, ctx, NULL);
        describe(result, actual, sizeof(actual));
        if ((result == NULL) ||
            (strcmp(actual, xp3ThreadClockExpected) != 0))
            state->mismatches++;
        xp3FreeSequence(result);

        result = xp3Evaluate(threadQNameExpr, ctx, NULL);
        describe(result, actual, sizeof(actual));
        if ((result == NULL) ||
            (strcmp(actual, xp3ThreadQNameExpected) != 0))
            state->mismatches++;
        xp3FreeSequence(result);

        result = xp3Evaluate(threadIdExpr, ctx, NULL);
        describe(result, actual, sizeof(actual));
        if ((result == NULL) || (strcmp(actual, xp3ThreadIdExpected) != 0))
            state->mismatches++;
        xp3FreeSequence(result);

        result = xp3Evaluate(threadDocExpr, ctx, NULL);
        describe(result, actual, sizeof(actual));
        if ((result == NULL) ||
            (strcmp(actual, xp3ThreadDocExpected) != 0))
            state->mismatches++;
        xp3FreeSequence(result);

        result = xp3Evaluate(threadFormatExpr, ctx, NULL);
        describe(result, actual, sizeof(actual));
        if ((result == NULL) ||
            (strcmp(actual, xp3ThreadFormatExpected) != 0))
            state->mismatches++;
        xp3FreeSequence(result);
    }
    if (state->resolverCalls != XP3_THREAD_DOC_URIS * XP3_EVALUATIONS)
        state->mismatches++;
    xp3FreeDynamicContext(ctx);
    return(NULL);
}

/* The shared document and expressions */
static void
testSetUp(void) {
    xp3StaticContext *sctx;

    threadDoc = xmlReadMemory(xp3ThreadDoc, (int) strlen(xp3ThreadDoc),
                              "threads.xml", NULL, 0);
    threadOtherDoc = xmlReadMemory(xp3ThreadOtherDoc,
                                   (int) strlen(xp3ThreadOtherDoc),
                                   "other.xml", NULL, 0);
    sctx = xp3NewStaticContext();
    if ((threadDoc == NULL) || (threadOtherDoc == NULL) || (sctx == NULL) ||
        (xp3DeclareVariable(sctx, NULL, BAD_CAST "v") < 0) ||
        (xp3DeclareNamespace(sctx, BAD_CAST "ex",
                             BAD_CAST "urn:example") < 0) ||
        (xp3RegisterFunction(sctx, BAD_CAST "ex:tag($s as xs:string) as "
                             "xs:string", 0, threadTag, (void *) "shared",
                             NULL) < 0) ||
        (xp3RegisterFunction(sctx, BAD_CAST "ex:twice($a as xs:integer) as "
                             "xs:integer", XP3_FUNCTION_DETERMINISTIC,
                             threadTwice, NULL, NULL) < 0) ||
        (xp3SetBaseURI(sctx, BAD_CAST "http://example.com/base/") < 0) ||
        (xp3DeclareDecimalFormat(sctx, BAD_CAST "urn:example", BAD_CAST "r",
                                 xp3ThreadFormat, 2) < 0) ||
        (xp3DeclareDecimalFormat(sctx, NULL, BAD_CAST "i1",
                                 xp3ThreadBrackets, 1) < 0)) {
        xp3TestFail("test set up");
        xp3FreeStaticContext(sctx);
        return;
    }
    threadExpr = xp3Compile(sctx, BAD_CAST xp3ThreadExpr, NULL);
    threadExtExpr = xp3Compile(sctx, BAD_CAST xp3ThreadExtExpr, NULL);
    threadRegexExpr = xp3Compile(sctx, BAD_CAST xp3ThreadRegexExpr, NULL);
    threadClockExpr = xp3Compile(sctx, BAD_CAST xp3ThreadClockExpr, NULL);
    threadQNameExpr = xp3Compile(sctx, BAD_CAST xp3ThreadQNameExpr, NULL);
    threadIdExpr = xp3Compile(sctx, BAD_CAST xp3ThreadIdExpr, NULL);
    threadDocExpr = xp3Compile(sctx, BAD_CAST xp3ThreadDocExpr, NULL);
    threadFormatExpr = xp3Compile(sctx, BAD_CAST xp3ThreadFormatExpr, NULL);
    xp3FreeStaticContext(sctx);
    xp3TestCheck((threadExpr != NULL) && (threadExtExpr != NULL) &&
                 (threadRegexExpr != NULL) && (threadClockExpr != NULL) &&
                 (threadQNameExpr != NULL) && (threadIdExpr != NULL) &&
                 (threadDocExpr != NULL) && (threadFormatExpr != NULL),
                 "expression compiled");
}

/* The expected result, from one thread first */
static void
testOneThread(void) {
    xp3DynamicContext *ctx;
    xp3Sequence *result;

    ctx = newThreadContext();
    if (ctx == NULL) {
        xp3TestFail("dynamic context set up");
        return;
    }
    result = xp3Evaluate(threadExpr, ctx, NULL);
    describe(result, expected, sizeof(expected));
    xp3FreeSequence(result);
    xp3FreeDynamicContext(ctx);
    /* For each $i: the item at ($i mod 3) + 1, $i * 2.5, then the same
     * eight values, with the exact value of the double 0.1 */
    if (strcmp(expected,
               "a 2.5 yes " XP3_EXACT_TENTH " 4 5 two three shared 5.5 "
               "2.5 5 yes " XP3_EXACT_TENTH " 4 5 two three shared 5.5 "
               "1 7.5 yes " XP3_EXACT_TENTH " 4 5 two three shared 5.5 "
               "a 10 yes " XP3_EXACT_TENTH " 4 5 two three shared 5.5 "
               "2.5 12.5 yes " XP3_EXACT_TENTH " 4 5 two three shared 5.5 "
               "1 15 yes " XP3_EXACT_TENTH " 4 5 two three shared 5.5") != 0)
        xp3TestFail("unexpected result %s", expected);
}

static void
testManyThreads(void) {
    pthread_t threads[XP3_THREADS];
    xp3ThreadState states[XP3_THREADS];
    int created = 0;
    int i;

    for (i = 0; i < XP3_THREADS; i++) {
        snprintf(states[i].label, sizeof(states[i].label), "t%d", i);
        states[i].mismatches = 0;
        states[i].resolverCalls = 0;
        if (pthread_create(&threads[i], NULL, evaluateMany,
                           &states[i]) != 0) {
            xp3TestFail("thread %d not created", i);
            break;
        }
        created++;
    }
    for (i = 0; i < created; i++) {
        pthread_join(threads[i], NULL);
        if (states[i].mismatches > 0)
            xp3TestFail("thread %d got %d wrong results", i,
                        states[i].mismatches);
    }
}

int
main(void) {
    xmlInitParser();

    XP3_TEST_RUN(testSetUp);
    /* Without the shared expressions, there is nothing to evaluate */
    if (xp3TestFailures() == 0) {
        XP3_TEST_RUN(testOneThread);
        XP3_TEST_RUN(testManyThreads);
    }

    xp3FreeExpr(threadExpr);
    xp3FreeExpr(threadExtExpr);
    xp3FreeExpr(threadRegexExpr);
    xp3FreeExpr(threadClockExpr);
    xp3FreeExpr(threadQNameExpr);
    xp3FreeExpr(threadIdExpr);
    xp3FreeExpr(threadDocExpr);
    xp3FreeExpr(threadFormatExpr);
    xmlFreeDoc(threadDoc);
    xmlFreeDoc(threadOtherDoc);
    return(xp3TestDone());
}
