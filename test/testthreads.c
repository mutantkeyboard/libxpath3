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
 * its calls in the thread's state. An eighth makes and calls function
 * items: closures, partial applications, a recursive function, items
 * that capture the focus, extension functions found by
 * fn:function-lookup in the expression's copy of the registry, and
 * fn:sort with a key function and fn:fold-left over nodes. A ninth
 * returns function items, which hold a reference to the shared
 * expression: the threads keep them while the expression is freed,
 * then call them through xp3CallFunction and free them, the last
 * reference to the expression going with one of them, on whichever
 * thread comes last. A tenth builds maps and arrays from constants
 * of the expression, nodes and $v, and merges, changes, sorts, looks
 * up, atomizes and compares them. An eleventh parses JSON with
 * fn:parse-json, a fallback function among the options, and reads it
 * with fn:json-doc, from a text resolver that each thread sets on its
 * own dynamic context, which serves a shared buffer and counts its
 * calls in the thread's state. A twelfth builds trees with
 * fn:parse-xml, fn:parse-xml-fragment, fn:json-to-xml and
 * fn:analyze-string, writes one back with fn:xml-to-json, and returns
 * nodes of a tree it built. A thirteenth calls the functions that read
 * the environment: the environment variables, which each thread sets
 * on its own dynamic context, the same resource through the
 * unparsed-text functions, a seeded and an unseeded random number
 * generator, fn:collation-key and fn:default-language. Last, one
 * thread reads the nodes of a result of the twelfth while another
 * reads the same nodes through a sequence made with
 * xp3NewNodeSequence(), and each frees its own: the tree goes with
 * whichever comes last, through a count that threads share
 * (doc/DESIGN.md 4.6). The test checks every result; under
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

/* Function items made and called: a recursive sum, a partial
 * application, closures over a path and over $v, references that
 * capture the focus, extension functions as items, and higher-order
 * functions with a closure over $v */
static const char xp3ThreadFuncExpr[] =
    "let $b := //b, $add := function($x, $y) { $x + $y }, "
    "$sum := function($f, $n) { if ($n le 0) then 0 "
    "else $n + $f($f, $n - 1) } "
    "return ($sum($sum, 10), $add(?, 1)(2), "
    "(for $i in 1 to 2 return function() { $b[$i] || $v }) ! .(), "
    "//a ! name#0 ! .(), function-lookup(xs:QName('ex:tag'), 1)('x'), "
    "function($f as function(xs:string) as item()*) { $f('y') }"
    "(ex:tag#1), upper-case#1 instance of function(xs:string?) as "
    "xs:string, sort(//b, (), function($e) { -string-length($e) }) ! "
    "string(), fold-left(//a, $v, function($acc, $a) { $acc || $a/@id }))";

/* Maps and arrays built from constants, nodes and $v, merged, changed,
 * sorted, looked up, atomized and compared */
static const char xp3ThreadMapExpr[] =
    "let $m := map:merge(for $i in 1 to 50 return "
    "map { 'k' || $i: ($i, 'v') }), "
    "$n := map { 'a': $v, 1.5: //b ! string(), 'c': map { 'd': 'e' } }, "
    "$a := array { //b ! string(), $v }, "
    "$s := array:sort(array:for-each(array { reverse(1 to 40) }, "
    "function($i) { $i * 2 })) "
    "return ($m?k7, map:size(map:put($m, 'k1', 0)), $n?a, $n(1.5e0), "
    "$n?c?d, map:keys(map:remove($n, ('a', 1.5))), "
    "map:for-each(map { 'x': 1 }, function($k, $v) { $k || $v }), "
    "deep-equal($m, map:merge(for $i in reverse(1 to 50) return "
    "map { 'k' || $i: ($i, 'v') })), "
    "$a?*, count(data([$a, 'k'])), $s?1, $s(40), "
    "array:size(array:remove($s, 1 to 10)), "
    "deep-equal($s, array { (1 to 40) ! (. * 2) }), "
    "map:find([$n], 'd')?1)";

static const char xp3ThreadMapExpected[] =
    "7 v 50 shared two three e c x1 true two three shared 4 2 80 30 true "
    "e";

/* JSON from a string and from the text resolver, which is asked once
 * per evaluation for the two calls with the same URI */
static const char xp3ThreadJsonExpr[] =
    "let $j := json-doc('data.json') "
    "return ($j?a?2, map:size($j), deep-equal($j, json-doc('data.json')), "
    "parse-json('{\"k\": [1, true, null, \"' || $v || '\"]}')?k?4, "
    "parse-json('[\"\\u0001\"]', "
    "map { 'fallback': function($s) { $v || $s } })?1, "
    "parse-json('{\"x\": 1, \"x\": 2}', "
    "map { 'duplicates': 'use-last' })?x)";

static const char xp3ThreadJsonExpected[] =
    "2.5 2 true shared shared\\u0001 2";

/* The resource of the text resolver */
static const char xp3ThreadJsonText[] =
    "{\"a\": [1, 2.5], \"b\": \"\\u00e9\"}";

/* The functions that read the environment; the text resolver is asked
 * once per evaluation for the three calls with the same URI */
static const char xp3ThreadEnvExpr[] =
    "(environment-variable('THREAD'), available-environment-variables(), "
    "string-length(unparsed-text('data.json')), "
    "count(unparsed-text-lines('data.json')), "
    "unparsed-text-available('data.json'), "
    "random-number-generator(42)?number, "
    "count(random-number-generator()?permute(1 to 10)), "
    "collation-key('A', 'http://www.w3.org/2005/xpath-functions/collation/"
    "html-ascii-case-insensitive'), default-language())";

/* Trees built from strings, JSON and a regular expression, one written
 * back as JSON, and nodes of a built tree in the result */
static const char xp3ThreadTreeExpr[] =
    "let $p := parse-xml('<a k=\"' || $v || '\"><b>1</b><b>2</b></a>'), "
    "$f := parse-xml-fragment('x<c/>' || $v), "
    "$j := json-to-xml('{\"a\": [1, \"' || $v || '\"]}'), "
    "$s := analyze-string($v, '(h)(a)?') "
    "return (string($p/a/@k), count($f/node()), string($f), "
    "xml-to-json($j), $s//fn:group ! string(), "
    "$s/fn:non-match ! string(), $p/a is $p/a, "
    "$p/a is parse-xml('<a/>')/a, $p//b)";

static const char xp3ThreadTreeExpected[] =
    "shared 3 xshared {\"a\":[1,\"shared\"]} h a s red true false 1 2";

/* Read from a node of a built tree, the first b of xp3ThreadTreeExpr */
static const char xp3ThreadReadExpr[] =
    "(string(.), string(../@k), count(//b), string(root()/a/b[last()]))";

static const char xp3ThreadReadExpected[] = "1 shared 2 2";

/* Function items that outlive their expression: a closure, a focus
 * captured, a partial application over $v and a constructor */
static const char xp3ThreadKeepExpr[] =
    "let $c := //c return (function($s) { $s || $c }, c ! name#0, "
    "concat(?, $v), xs:double#1)";

static const char xp3ThreadKeepExpected[] = "x4.5 c xshared 2";

/* The results of xp3ThreadKeepExpr each thread keeps */
#define XP3_KEPT 50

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
static xp3Expr *threadFuncExpr;
static xp3Expr *threadMapExpr;
static xp3Expr *threadKeepExpr;
static xp3Expr *threadJsonExpr;
static xp3Expr *threadTreeExpr;
static xp3Expr *threadReadExpr;
static xp3Expr *threadEnvExpr;
static char expected[4096];

/* What one thread evaluates with and finds */
typedef struct {
    char label[16];             /* the user data of its dynamic context */
    int mismatches;
    int resolverCalls;          /* of the resolver of its context */
    int textCalls;              /* of its text resolver */
    xp3Sequence *kept[XP3_KEPT]; /* results of threadKeepExpr */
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

/* The text resolver of a thread: the shared buffer, by its URI
 * relative to the static base URI, copied for the library to free */
static int
threadResolveText(const xmlChar *uri, void *userData, unsigned char **data,
                  size_t *size) {
    xp3ThreadState *state = userData;
    size_t len = sizeof(xp3ThreadJsonText) - 1;

    state->textCalls++;
    if (!xmlStrEqual(uri, BAD_CAST "http://example.com/base/data.json"))
        return(-1);
    *data = xmlMalloc(len);
    if (*data == NULL)
        return(-1);
    memcpy(*data, xp3ThreadJsonText, len);
    *size = len;
    return(0);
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
    char variable[32];
    const char *env[2];
    char extExpected[128];
    char funcExpected[256];
    char envExpected[128];
    char actual[4096];
    int i;

    snprintf(variable, sizeof(variable), "THREAD=%s", state->label);
    env[0] = variable;
    env[1] = NULL;
    if ((ctx == NULL) ||
        (xp3SetDynamicContextUserData(ctx, state->label) < 0) ||
        (xp3SetDocumentResolver(ctx, threadResolve, state) < 0) ||
        (xp3SetTextResolver(ctx, threadResolveText, state) < 0) ||
        (xp3SetEnvironment(ctx, env) < 0)) {
        state->mismatches++;
        xp3FreeDynamicContext(ctx);
        return(NULL);
    }
    snprintf(extExpected, sizeof(extExpected),
             "shared:%s:1 shared:%s:2 shared:%s:3 42", state->label,
             state->label, state->label);
    snprintf(funcExpected, sizeof(funcExpected),
             "55 3 twoshared threeshared a a shared:%s:x shared:%s:y true "
             "three two sharedi1i2",
             state->label, state->label);
    snprintf(envExpected, sizeof(envExpected),
             "%s THREAD 30 1 true 0.4602514053590976 10 YQ== en",
             state->label);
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

        result = xp3Evaluate(threadFuncExpr, ctx, NULL);
        describe(result, actual, sizeof(actual));
        if ((result == NULL) || (strcmp(actual, funcExpected) != 0))
            state->mismatches++;
        xp3FreeSequence(result);

        result = xp3Evaluate(threadMapExpr, ctx, NULL);
        describe(result, actual, sizeof(actual));
        if ((result == NULL) || (strcmp(actual, xp3ThreadMapExpected) != 0))
            state->mismatches++;
        xp3FreeSequence(result);

        result = xp3Evaluate(threadJsonExpr, ctx, NULL);
        describe(result, actual, sizeof(actual));
        if ((result == NULL) || (strcmp(actual, xp3ThreadJsonExpected) != 0))
            state->mismatches++;
        xp3FreeSequence(result);

        result = xp3Evaluate(threadTreeExpr, ctx, NULL);
        describe(result, actual, sizeof(actual));
        if ((result == NULL) || (strcmp(actual, xp3ThreadTreeExpected) != 0))
            state->mismatches++;
        xp3FreeSequence(result);

        result = xp3Evaluate(threadEnvExpr, ctx, NULL);
        describe(result, actual, sizeof(actual));
        if ((result == NULL) || (strcmp(actual, envExpected) != 0))
            state->mismatches++;
        xp3FreeSequence(result);

        if (i < XP3_KEPT) {
            state->kept[i] = xp3Evaluate(threadKeepExpr, ctx, NULL);
            if (xp3SequenceLength(state->kept[i]) != 4)
                state->mismatches++;
        }
    }
    if (state->resolverCalls != XP3_THREAD_DOC_URIS * XP3_EVALUATIONS)
        state->mismatches++;
    if (state->textCalls != 2 * XP3_EVALUATIONS)
        state->mismatches++;
    xp3FreeDynamicContext(ctx);
    return(NULL);
}

/* Call a kept function item with one string argument, or none if arg
 * is NULL, and append the result's string value to out */
static int
callKept(const xp3Sequence *seq, size_t index, const char *arg, char *out,
         size_t size) {
    const xmlChar *text = BAD_CAST arg;
    xp3Sequence *args[1];
    xp3Sequence *result;
    xmlChar *str;
    size_t used = strlen(out);

    args[0] = NULL;
    if (arg != NULL) {
        args[0] = xp3NewStringSequence(&text, 1);
        if (args[0] == NULL)
            return(-1);
    }
    result = xp3CallFunction(seq, index, NULL, args, (arg != NULL), NULL);
    xp3FreeSequence(args[0]);
    str = xp3SequenceStringValue(result, 0);
    xp3FreeSequence(result);
    if (str == NULL)
        return(-1);
    snprintf(out + used, size - used, "%s%s", (used > 0) ? " " : "",
             (const char *) str);
    xmlFree(str);
    return(0);
}

/* One thread, after the expression is freed: call the function items
 * it kept, and free them */
static void *
callManyKept(void *arg) {
    xp3ThreadState *state = arg;
    char actual[256];
    int i;

    for (i = 0; i < XP3_KEPT; i++) {
        const xp3Sequence *seq = state->kept[i];

        actual[0] = 0;
        if ((callKept(seq, 0, "x", actual, sizeof(actual)) < 0) ||
            (callKept(seq, 1, NULL, actual, sizeof(actual)) < 0) ||
            (callKept(seq, 2, "x", actual, sizeof(actual)) < 0) ||
            (callKept(seq, 3, "2", actual, sizeof(actual)) < 0) ||
            (strcmp(actual, xp3ThreadKeepExpected) != 0))
            state->mismatches++;
        xp3FreeSequence(state->kept[i]);
        state->kept[i] = NULL;
    }
    return(NULL);
}

/* A thread that reads a node of a built tree, then frees the sequence
 * it reads the node from */
typedef struct {
    xp3Sequence *seq;
    size_t index;               /* of the node in seq */
    int mismatches;
} xp3TreeReader;

static void *
readTree(void *arg) {
    xp3TreeReader *reader = arg;
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    char actual[256];
    int i;

    if ((ctx == NULL) ||
        (xp3SetContextNode(ctx, xp3SequenceNode(reader->seq,
                                                reader->index)) < 0))
        reader->mismatches++;
    for (i = 0; (reader->mismatches == 0) && (i < XP3_EVALUATIONS); i++) {
        xp3Sequence *result = xp3Evaluate(threadReadExpr, ctx, NULL);

        describe(result, actual, sizeof(actual));
        if ((result == NULL) || (strcmp(actual, xp3ThreadReadExpected) != 0))
            reader->mismatches++;
        xp3FreeSequence(result);
    }
    xp3FreeDynamicContext(ctx);
    xp3FreeSequence(reader->seq);
    reader->seq = NULL;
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
    threadFuncExpr = xp3Compile(sctx, BAD_CAST xp3ThreadFuncExpr, NULL);
    threadMapExpr = xp3Compile(sctx, BAD_CAST xp3ThreadMapExpr, NULL);
    threadKeepExpr = xp3Compile(sctx, BAD_CAST xp3ThreadKeepExpr, NULL);
    threadJsonExpr = xp3Compile(sctx, BAD_CAST xp3ThreadJsonExpr, NULL);
    threadTreeExpr = xp3Compile(sctx, BAD_CAST xp3ThreadTreeExpr, NULL);
    threadReadExpr = xp3Compile(sctx, BAD_CAST xp3ThreadReadExpr, NULL);
    threadEnvExpr = xp3Compile(sctx, BAD_CAST xp3ThreadEnvExpr, NULL);
    xp3FreeStaticContext(sctx);
    xp3TestCheck((threadExpr != NULL) && (threadExtExpr != NULL) &&
                 (threadRegexExpr != NULL) && (threadClockExpr != NULL) &&
                 (threadQNameExpr != NULL) && (threadIdExpr != NULL) &&
                 (threadDocExpr != NULL) && (threadFormatExpr != NULL) &&
                 (threadFuncExpr != NULL) && (threadMapExpr != NULL) &&
                 (threadKeepExpr != NULL) && (threadJsonExpr != NULL) &&
                 (threadTreeExpr != NULL) && (threadReadExpr != NULL) &&
                 (threadEnvExpr != NULL), "expression compiled");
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

/* Run func in XP3_THREADS threads, one for each state, and check
 * their results */
static void
runThreads(void *(*func)(void *), xp3ThreadState *states) {
    pthread_t threads[XP3_THREADS];
    int created = 0;
    int i;

    for (i = 0; i < XP3_THREADS; i++) {
        if (pthread_create(&threads[i], NULL, func, &states[i]) != 0) {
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

static void
testManyThreads(void) {
    xp3ThreadState states[XP3_THREADS];
    int i;
    int j;

    memset(states, 0, sizeof(states));
    for (i = 0; i < XP3_THREADS; i++)
        snprintf(states[i].label, sizeof(states[i].label), "t%d", i);
    runThreads(evaluateMany, states);

    /* The function items the threads kept outlive the expression */
    xp3FreeExpr(threadKeepExpr);
    threadKeepExpr = NULL;
    runThreads(callManyKept, states);
    for (i = 0; i < XP3_THREADS; i++) {
        for (j = 0; j < XP3_KEPT; j++)
            xp3FreeSequence(states[i].kept[j]);
    }
}

/* Two threads read the same nodes of a built tree, one through the
 * result that holds them, one through a sequence made from them, and
 * each frees its own */
static void
testSharedTree(void) {
    xp3DynamicContext *ctx = newThreadContext();
    xp3TreeReader readers[2];
    pthread_t threads[2];
    xmlNodePtr nodes[1];
    xp3Sequence *result = NULL;
    size_t length;
    int created = 0;
    int i;

    if (ctx != NULL)
        result = xp3Evaluate(threadTreeExpr, ctx, NULL);
    xp3FreeDynamicContext(ctx);
    /* The first b of the result, read from the result and from a
     * sequence of its own */
    length = xp3SequenceLength(result);
    nodes[0] = NULL;
    if (length >= 2)
        nodes[0] = xp3SequenceNode(result, length - 2);
    memset(readers, 0, sizeof(readers));
    readers[0].seq = result;
    readers[0].index = length - 2;
    if (nodes[0] != NULL)
        readers[1].seq = xp3NewNodeSequence(nodes, 1);
    if (readers[1].seq == NULL) {
        xp3TestFail("node sequence made");
        xp3FreeSequence(readers[0].seq);
        return;
    }

    for (i = 0; i < 2; i++) {
        if (pthread_create(&threads[i], NULL, readTree, &readers[i]) != 0) {
            xp3TestFail("thread %d not created", i);
            break;
        }
        created++;
    }
    for (i = 0; i < created; i++)
        pthread_join(threads[i], NULL);
    for (i = 0; i < 2; i++) {
        if (readers[i].mismatches > 0)
            xp3TestFail("reader %d got %d wrong results", i,
                        readers[i].mismatches);
        xp3FreeSequence(readers[i].seq);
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
        XP3_TEST_RUN(testSharedTree);
    }

    xp3FreeExpr(threadExpr);
    xp3FreeExpr(threadExtExpr);
    xp3FreeExpr(threadRegexExpr);
    xp3FreeExpr(threadClockExpr);
    xp3FreeExpr(threadQNameExpr);
    xp3FreeExpr(threadIdExpr);
    xp3FreeExpr(threadDocExpr);
    xp3FreeExpr(threadFormatExpr);
    xp3FreeExpr(threadFuncExpr);
    xp3FreeExpr(threadMapExpr);
    xp3FreeExpr(threadKeepExpr);
    xp3FreeExpr(threadJsonExpr);
    xp3FreeExpr(threadTreeExpr);
    xp3FreeExpr(threadReadExpr);
    xp3FreeExpr(threadEnvExpr);
    xmlFreeDoc(threadDoc);
    xmlFreeDoc(threadOtherDoc);
    return(xp3TestDone());
}
