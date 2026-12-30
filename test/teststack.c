/*
 * teststack.c: the deepest expressions fit in a small stack
 *
 * The parser's nesting limit and the bound on the depth of the tree
 * exist so that deep nesting fails with XPDY0130 instead of overflowing
 * the stack. For each shape of nesting, and for mixes of shapes in one
 * expression, this test finds the deepest expression that the default
 * limits accept, then parses, compiles (with folding) and evaluates it
 * in a thread whose stack is 1 MB less a margin (doc/DESIGN.md 7.3).
 * 1 MB is the stack of an MSVC program's main thread and a common size
 * for threads elsewhere. A limit that is too high for some compiler's
 * frames makes this test crash there. The evaluation has the default
 * limit on its own nesting, which these expressions must stay below,
 * and which must stop recursion through function items in the same
 * stack. Long chains of function items must be freed and typed in it
 * too, and so must maps nested in maps and arrays nested in arrays,
 * and recursion through them in atomization, array:flatten,
 * fn:deep-equal, map:find and type matching stays within the stack,
 * and so do JSON texts nested deeper than the limit and recursion
 * through the fallback function of fn:parse-json. The trees the library
 * builds and reads may be deeper than any expression, and these fit in
 * the same stack too: fn:json-to-xml and fn:xml-to-json at the deepest
 * nesting the default limit accepts, both on 100,000 levels with a
 * limit above that, fn:xml-to-json of a tree that deep with the default
 * limit, and freeing such trees.
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
  #include <windows.h>
  #define XP3_STACK_THREADS
#elif defined(XP3_HAVE_PTHREAD)
  #include <pthread.h>
  #define XP3_STACK_THREADS
#endif

#include <libxml/parser.h>
#include <libxml/tree.h>

#include <libxpath3/xpath3.h>

#include "testtap.h"

/*
 * Sanitizers and coverage counters make frames several times larger:
 * under ASan the deepest parentheses take about three times the stack
 * of an optimized build. Those builds check for memory errors, not
 * for stack size, so they get 8 MB, the usual main-thread stack on
 * Linux and macOS. XP3_COVERAGE comes from the build system, as
 * compilers don't define a macro for coverage.
 */
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
  #define XP3_STACK_INSTRUMENTED
#elif defined(__has_feature)
  #if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
    #define XP3_STACK_INSTRUMENTED
  #endif
#endif
#ifdef XP3_COVERAGE
  #define XP3_STACK_INSTRUMENTED
#endif
/*
 * The limits are measured for optimized builds. Without optimization
 * the mixes take about 720 KB of the 768 with clang on arm64, and
 * other compilers' frames may be larger, so unoptimized builds, such
 * as CMake's default, get 8 MB too. MSVC's CI build is Release.
 */
#if defined(__GNUC__) && !defined(__OPTIMIZE__)
  #define XP3_STACK_INSTRUMENTED
#endif

/*
 * 1 MB less a margin of 256 KB. The margin is for the frames of the
 * application below the library's, and for compilers whose frames
 * are larger than those measured: the limit is chosen from the frames
 * of clang and estimated for MSVC (doc/DESIGN.md 7.3).
 */
#ifdef XP3_STACK_INSTRUMENTED
  #define XP3_STACK_SIZE (8 * 1024 * 1024)
#else
  #define XP3_STACK_SIZE (1024 * 1024 - 256 * 1024)
#endif

/* No shape is accepted this deep, whatever the limit's cost per level */
#define XP3_MAX_LEVELS 100000

/* Elements nested in the document, more than the levels of predicates
 * the limit accepts, so that each predicate is evaluated */
#define XP3_DOC_LEVELS 1000

/*
 * A shape of nesting: head, then pre repeated, leaf, and post
 * repeated, as many times as there are levels. $x is a declared
 * variable, so an expression that uses it is evaluated when it runs;
 * one with only constants is evaluated by folding while it compiles.
 */
typedef struct {
    const char *name;
    const char *head;
    const char *pre;
    const char *leaf;
    const char *post;
} xp3StackShape;

static const xp3StackShape xp3StackShapes[] = {
    { "parentheses",          "", "(",            "$x", ")" },
    { "predicates",           "", "a[",           "1",  "]" },
    { "unary signs",          "", "-",            "$x", "" },
    { "folded unary signs",   "", "-",            "1",  "" },
    { "additions",            "", "$x + ",        "$x", "" },
    { "folded additions",     "", "1 + ",         "1",  "" },
    { "arrows",               "", "",             "$x", " => abs()" },
    { "folded arrows",        "", "",             "1",  " => abs()" },
    { "function calls",       "", "abs(",         "$x", ")" },
    { "if",                   "", "if ($x) then ", "$x", " else 0" },
    { "for",                  "", "for $v in $x return ", "$v", "" },
    { "let",                  "", "let $v := $x return ", "$v", "" },
    { "some",                 "", "some $v in $x satisfies ", "$v", "" },
    { "square arrays",        "", "[",            "$x", "]" },
    { "curly arrays",         "", "array {",      "$x", "}" },
    { "array lookups",        "", "[",            "$x", "]?1" },
    { "maps",                 "", "map {1: ",     "$x", "}" },
    { "lookups",              "", "map {1: ",     "$x", "}?1" },
    { "inline functions",     "", "function () {", "1", "}" },
    { "function types",       "$x instance of ", "function() as ",
      "item()", "" },
    /* The deepest map and array types matched against a deeper map or
     * array: matching recurses once per level of the type */
    { "map types",
      "fold-left(1 to 100000, 1, function($m, $i) { map { 1: $m } }) "
      "instance of ", "map(xs:integer, ", "item()", ")" },
    { "array types",
      "fold-left(1 to 100000, 1, function($a, $i) { [$a] }) "
      "instance of ", "array(", "item()", ")" }
};

#define XP3_SHAPE_COUNT \
    (sizeof(xp3StackShapes) / sizeof(xp3StackShapes[0]))

/*
 * A mix of shapes: units nested in each other, each made of open, the
 * next unit (the leaf in the innermost one), its share of the links,
 * and close. The levels are the links, spread evenly over the units.
 * The parser gives back the cost of a chain when it ends, so chains in
 * parentheses nest deeper than any shape alone, up to the bound on the
 * depth of the tree. Each link is a level of the tree on the deepest
 * path, so one level more is one link more.
 */
typedef struct {
    const char *name;
    int units;
    const char *open;
    const char *leaf;
    const char *link;
    const char *close;
    int bound;          /* stopped by the bound on the tree, or else
                         * by the parse limit */
} xp3StackMix;

static const xp3StackMix xp3StackMixes[] = {
    /* 600 unary signs before a chain of additions: the parse limit
     * stops the chain before the tree is as deep as the bound */
    { "signs and additions",        600, "-",  "$x", " + 1",     "", 0 },
    { "additions in parentheses",    20, "(",  "$x", " + 1",     ")", 1 },
    /* the same with a call of an extension function at the deepest
     * node, which must not count a level of the evaluation depth of
     * its own: only a call back does (xp3FunctionCallItem()) */
    { "extension call in parentheses", 20, "(", "ex:one()", " + 1", ")",
      1 },
    { "arrows in parentheses",       20, "(",  "$x", " => abs()", ")", 1 },
    { "simple maps in parentheses",  20, "(",  "$x", " ! .",     ")", 1 },
    /* the path through the predicates is the deepest one */
    { "simple maps in predicates",  100, "a[", "1",  " ! .",     "]", 1 },
    /* the most stack per level of the tree: unions, with a range in
     * each of 190 parentheses, close to the most the parse limit
     * allows. It is folded while compiling. */
    { "unions and ranges",          190, "(",  "()", " | ()",    " to 1)", 1 }
};

#define XP3_MIX_COUNT \
    (sizeof(xp3StackMixes) / sizeof(xp3StackMixes[0]))

/*
 * Recursion through function items, which no parse limit bounds: the
 * evaluation's limit on its nesting must stop each with XPDY0130 before
 * the stack runs out. Each level of the recursion takes the frames of a
 * dynamic call and of the body of the function, and the partial
 * application and the coerced function add a hop of their own. A call
 * of a function item counts two levels of the limit, because these
 * frames are larger than those of a level of the tree: with the
 * weight of one, the direct recursion needed 817 KB with MSVC and
 * 839 KB with MinGW (doc/DESIGN.md 7.3). A higher-order function and
 * an extension function that calls its argument back
 * (xp3FunctionCallItem()) add the frames of their call to each level,
 * so a call of an item from a higher-order function, and a call back
 * from an extension function, count one level more.
 */
static const char *const xp3StackRecursions[] = {
    "let $f := function($f, $n) { $f($f, $n + 1) } return $f($f, 0)",
    "let $f := function($f, $n) { 1 + $f($f, $n + 1) } "
    "return $f($f, 0)",
    "let $f := function($f, $n) { ($n, $n + 1) ! $f($f, .)[1] } "
    "return $f($f, 0)",
    "let $f := function($f, $n) { $f(?, $n + 1)($f) } return $f($f, 0)",
    "let $f := function($f as function(item()*, item()*) as item()*, $n) "
    "{ $f($f, $n + 1) } return $f($f, 0)",
    "let $f := function($n, $f) { $n + 1 => $f($f) } return $f(0, $f)",
    "let $f := function($f, $n) { for-each(1, function($x) "
    "{ $f($f, $n + 1) }) } return $f($f, 0)",
    "let $f := function($f, $n) { ex:recurse($f, $n + 1) } "
    "return $f($f, 0)",
    /* Chains of partial applications through fn:sort and through an
     * extension that calls back: no node is evaluated per level, so
     * each takes the frames of the calls only */
    "let $p := fold-left(1 to 3000, data#1, function($acc, $i) "
    "{ sort#3(?, (), $acc) }) return $p(1)",
    "let $p := fold-left(1 to 3000, data#1, function($acc, $i) "
    "{ ex:call1($acc, ?) }) return $p(1)",
    /* fn:deep-equal recurses through nested maps */
    "let $a := fold-left(1 to 100000, 1, function($m, $i) "
    "{ map { 1: $m } }), $b := fold-left(1 to 100000, 1, "
    "function($m, $i) { map { 1: $m } }) return deep-equal($a, $b)",
    /* So do atomization, array:flatten, fn:deep-equal and map:find
     * through nested arrays */
    "data(fold-left(1 to 100000, 1, function($a, $i) { [$a] }))",
    "array:flatten(fold-left(1 to 100000, 1, function($a, $i) "
    "{ [$a] }))",
    "let $a := fold-left(1 to 100000, 1, function($a, $i) { [$a] }), "
    "$b := fold-left(1 to 100000, 1, function($a, $i) { [$a] }) "
    "return deep-equal($a, $b)",
    "map:find(fold-left(1 to 100000, 1, function($a, $i) "
    "{ [map { 2: $a }] }), 1)",
    /* A JSON text nested deeper than the limit: fn:parse-json keeps
     * the open objects and arrays on a stack of its own */
    "parse-json(string-join((1 to 100000) ! '[{\"a\":'))",
    /* Recursion through the fallback function of fn:parse-json */
    "let $f := function($f, $s) { parse-json('[\"\\u0001\"]', "
    "map { 'fallback': $f($f, ?) })?1 } return $f($f, '')"
};

#define XP3_RECURSION_COUNT \
    (sizeof(xp3StackRecursions) / sizeof(xp3StackRecursions[0]))

/*
 * Chains of function items, each holding the one before: head, then
 * link repeated count times, then tail. No parse limit bounds them, as
 * the links are a list, not nesting; the length of the expression,
 * 1 MB, bounds the closures to about 40,000. Freeing a chain and reading its
 * types must not recurse per link; calling through one may, and the
 * limit on the evaluation's nesting stops that with XPDY0130.
 */
typedef struct {
    const char *name;
    const char *head;
    const char *link;
    const char *tail;
    int count;
    const char *expected;       /* "" or the error code */
} xp3StackChain;

static const xp3StackChain xp3StackChains[] = {
    /* A partial application of a partial application is made from
     * the original, so these are no chain */
    { "partial applications", "count(upper-case#1", "(?)", ")", 200000,
      "" },
    { "calls of partial applications", "upper-case#1", "(?)", "('a')",
      200000, "" },
    { "types of partial applications", "upper-case#1", "(?)",
      " instance of function(xs:string?) as xs:string", 200000, "" },
    /* The result holds the chains, so they are freed with it, after
     * the variables */
    { "closures", "let $g := 1", ", $g := function() { $g }",
      " return $g", 30000, "" },
    { "calls through closures", "let $g := function() { 1 }",
      ", $g := function() { $g() }", " return $g()", 30000, "XPDY0130" },
    { "coerced functions",
      "let $id := function($f as function(xs:string) as xs:string) "
      "{ $f }, $c := upper-case#1", ", $c := $id($c)",
      " return ($c instance of function(xs:string) as xs:string, "
      "function-arity($c), function-name($c), $c)", 60000, "" },
    { "calls through coerced functions",
      "let $id := function($f as function(xs:string) as xs:string) "
      "{ $f }, $c := upper-case#1", ", $c := $id($c)", " return $c('a')",
      60000, "XPDY0130" },
    /* Maps nested in the values of maps */
    { "nested maps", "let $m := 1", ", $m := map { 1: $m }",
      " return ($m instance of map(xs:integer, map(*)), $m)", 30000, "" },
    { "comparing nested maps", "let $m := 1", ", $m := map { 1: $m }",
      " return deep-equal($m, $m)", 30000, "XPDY0130" },
    /* Arrays nested in the members of arrays */
    { "nested arrays", "let $a := 1", ", $a := [$a]",
      " return ($a instance of array(array(*)), $a)", 30000, "" },
    { "atomizing nested arrays", "let $a := 1", ", $a := [$a]",
      " return data($a)", 30000, "XPDY0130" }
};

#define XP3_CHAIN_COUNT \
    (sizeof(xp3StackChains) / sizeof(xp3StackChains[0]))

/*
 * Trees deeper than any expression. fn:json-to-xml keeps the open
 * objects and arrays on a stack of its own and fn:xml-to-json walks its
 * input with one, each counting a level of the evaluation's nesting
 * per level of the tree; libxml2 frees a tree without recursing. Each
 * expression runs with the context node at the root of
 * XP3_TREE_LEVELS fn:array elements, each inside the one before,
 * either with the default limit on the evaluation's nesting or with
 * one above XP3_TREE_LEVELS. $t is a JSON text as deep.
 */
#define XP3_TREE_LEVELS 100000

#define XP3_TREE_JSON \
    "let $t := string-join((1 to 100000) ! '[') || " \
    "string-join((1 to 100000) ! ']') return "

typedef struct {
    const char *name;
    const char *expr;
    int highLimit;              /* the limit above XP3_TREE_LEVELS */
    const char *expected;       /* the string value, or "error:CODE" */
} xp3StackTree;

static const xp3StackTree xp3StackTrees[] = {
    { "a deep JSON text", XP3_TREE_JSON "json-to-xml($t)", 0,
      "error:XPDY0130" },
    { "a deep JSON text, high limit",
      XP3_TREE_JSON "count(json-to-xml($t)//fn:array)", 1, "100000" },
    { "a deep JSON text and back, high limit",
      XP3_TREE_JSON "string-length(xml-to-json(json-to-xml($t)))", 1,
      "200000" },
    { "a deep tree to JSON", "xml-to-json(.)", 0, "error:XPDY0130" },
    { "a deep tree to JSON, high limit",
      "string-length(xml-to-json(.))", 1, "200000" },
    /* libxml2's own limit on nesting, never XML_PARSE_HUGE */
    { "a deep XML text, high limit",
      "parse-xml(string-join((1 to 100000) ! '<a>') || "
      "string-join((1 to 100000) ! '</a>'))", 1, "error:FODC0006" }
};

#define XP3_TREE_COUNT \
    (sizeof(xp3StackTrees) / sizeof(xp3StackTrees[0]))

static xp3StaticContext *staticCtx;
static xp3DynamicContext *dynamicCtx;
static xmlDocPtr stackDoc;
static xmlDocPtr treeDoc;
static xp3DynamicContext *treeCtx;
static xp3DynamicContext *treeHighCtx;

/* ex:recurse($f, $n): $f($f, $n), within the evaluation */
static xp3Sequence *
extRecurse(xp3FunctionCall *call, xp3Sequence **args, int count,
           void *userData) {
    (void) count;
    (void) userData;
    return(xp3FunctionCallItem(call, args[0], 0, args, 2));
}

/* ex:call1($f, $x): $f($x), within the evaluation */
static xp3Sequence *
extCall1(xp3FunctionCall *call, xp3Sequence **args, int count,
         void *userData) {
    (void) count;
    (void) userData;
    return(xp3FunctionCallItem(call, args[0], 0, &args[1], 1));
}

/* ex:one(): 1, nondeterministic, so that it is never folded */
static xp3Sequence *
extOne(xp3FunctionCall *call, xp3Sequence **args, int count,
       void *userData) {
    const int64_t one = 1;

    (void) call;
    (void) args;
    (void) count;
    (void) userData;
    return(xp3NewIntegerSequence(&one, 1));
}

/* What the thread found for one shape or mix. Checked in the main
 * thread. */
typedef struct {
    const xp3StackShape *shape; /* the shape, or NULL */
    const xp3StackMix *mix;     /* or the mix, or NULL */
    const char *recursion;      /* or a recursion, or NULL */
    const xp3StackChain *chain; /* or a chain, or NULL */
    const xp3StackTree *tree;   /* or a tree, or NULL */
    int json;                   /* or the deepest fn:json-to-xml */
    int levels;                 /* the deepest accepted, or -1 */
    char deeper[32];            /* the error one level deeper */
    int byBound;                /* that error is from the tree bound */
    int compiled;
    char evaluated[32];         /* "" or the error code; for a tree,
                                 * the string value or "error:CODE" */
} xp3StackResult;

static void
check(int cond, const char *what) {
    xp3TestCheck(cond, what);
}

#ifdef XP3_STACK_THREADS

/* The expression of a shape with levels levels. Returns a malloc'ed
 * string, or NULL. */
static char *
buildExpression(const xp3StackShape *shape, int levels) {
    size_t headLen = strlen(shape->head);
    size_t preLen = strlen(shape->pre);
    size_t leafLen = strlen(shape->leaf);
    size_t postLen = strlen(shape->post);
    size_t size = headLen + leafLen + 1 +
                  (preLen + postLen) * (size_t) levels;
    char *ret = malloc(size);
    char *cur = ret;
    int i;

    if (ret == NULL)
        return(NULL);
    memcpy(cur, shape->head, headLen);
    cur += headLen;
    for (i = 0; i < levels; i++) {
        memcpy(cur, shape->pre, preLen);
        cur += preLen;
    }
    memcpy(cur, shape->leaf, leafLen);
    cur += leafLen;
    for (i = 0; i < levels; i++) {
        memcpy(cur, shape->post, postLen);
        cur += postLen;
    }
    *cur = 0;
    return(ret);
}

/* The expression of a mix with levels links. Returns a malloc'ed
 * string, or NULL. */
static char *
buildMix(const xp3StackMix *mix, int levels) {
    size_t openLen = strlen(mix->open);
    size_t leafLen = strlen(mix->leaf);
    size_t linkLen = strlen(mix->link);
    size_t closeLen = strlen(mix->close);
    size_t size = leafLen + 1 + (openLen + closeLen) * (size_t) mix->units +
                  linkLen * (size_t) levels;
    char *ret = malloc(size);
    char *cur = ret;
    int i;
    int j;

    if (ret == NULL)
        return(NULL);
    for (i = 0; i < mix->units; i++) {
        memcpy(cur, mix->open, openLen);
        cur += openLen;
    }
    memcpy(cur, mix->leaf, leafLen);
    cur += leafLen;
    for (i = 0; i < mix->units; i++) {
        int links = levels / mix->units;

        if (i < levels % mix->units)
            links++;
        for (j = 0; j < links; j++) {
            memcpy(cur, mix->link, linkLen);
            cur += linkLen;
        }
        memcpy(cur, mix->close, closeLen);
        cur += closeLen;
    }
    *cur = 0;
    return(ret);
}

/*
 * Compile the shape or mix of a result with levels levels. Returns the
 * compiled expression, or NULL with the error code in code
 * ("NO_MEMORY" if the string couldn't be built).
 */
static xp3Expr *
compileShape(xp3StackResult *result, int levels, char *code,
             size_t size) {
    char *str;
    xp3Error *err = NULL;
    xp3Expr *expr;

    if (result->shape != NULL)
        str = buildExpression(result->shape, levels);
    else
        str = buildMix(result->mix, levels);
    code[0] = 0;
    if (str == NULL) {
        snprintf(code, size, "NO_MEMORY");
        return(NULL);
    }
    expr = xp3Compile(staticCtx, BAD_CAST str, &err);
    if (err != NULL) {
        const char *msg = (const char *) xp3ErrorMessage(err);

        snprintf(code, size, "%s", (const char *) xp3ErrorCode(err));
        result->byBound = (msg != NULL) &&
                          (strstr(msg, "levels deep") != NULL);
    }
    xp3ErrorFree(err);
    free(str);
    return(expr);
}

/*
 * In the thread: find the deepest expression of the shape or mix that
 * the limits accept, by doubling and then halving the number of
 * levels, then evaluate it. An expression beyond the limits fails
 * while parsing, at the limit, so the search never goes deeper.
 */
static void
runShape(xp3StackResult *result) {
    char code[32];
    xp3Expr *expr;
    xp3Error *err = NULL;
    xp3Sequence *seq;
    int good = 0;
    int bad = 1;

    result->levels = -1;
    for (;;) {
        expr = compileShape(result, bad, code, sizeof(code));
        xp3FreeExpr(expr);
        if (expr == NULL)
            break;
        good = bad;
        if (bad >= XP3_MAX_LEVELS)
            return;
        bad *= 2;
    }
    if (strcmp(code, "XPDY0130") != 0) {
        snprintf(result->deeper, sizeof(result->deeper), "%s", code);
        return;
    }
    while (bad - good > 1) {
        int middle = good + (bad - good) / 2;

        expr = compileShape(result, middle, code, sizeof(code));
        xp3FreeExpr(expr);
        if (expr != NULL) {
            good = middle;
        } else if (strcmp(code, "XPDY0130") == 0) {
            bad = middle;
        } else {
            snprintf(result->deeper, sizeof(result->deeper), "%s", code);
            return;
        }
    }
    result->levels = good;
    snprintf(result->deeper, sizeof(result->deeper), "XPDY0130");

    expr = compileShape(result, good, code, sizeof(code));
    if (expr == NULL)
        return;
    result->compiled = 1;
    seq = xp3Evaluate(expr, dynamicCtx, &err);
    if (err != NULL)
        snprintf(result->evaluated, sizeof(result->evaluated), "%s",
                 (const char *) xp3ErrorCode(err));
    else if (seq == NULL)
        snprintf(result->evaluated, sizeof(result->evaluated), "no result");
    xp3FreeSequence(seq);
    xp3ErrorFree(err);
    xp3FreeExpr(expr);
}

/* In the thread: compile and evaluate a recursion, and record the error
 * of the evaluation */
static void
runRecursion(xp3StackResult *result) {
    xp3Expr *expr;
    xp3Error *err = NULL;
    xp3Sequence *seq;

    expr = xp3Compile(staticCtx, BAD_CAST result->recursion, &err);
    if (expr == NULL) {
        xp3ErrorFree(err);
        return;
    }
    result->compiled = 1;
    seq = xp3Evaluate(expr, dynamicCtx, &err);
    if (err != NULL)
        snprintf(result->evaluated, sizeof(result->evaluated), "%s",
                 (const char *) xp3ErrorCode(err));
    xp3FreeSequence(seq);
    xp3ErrorFree(err);
    xp3FreeExpr(expr);
}

/* The expression of a chain. Returns a malloc'ed string, or NULL. */
static char *
buildChain(const xp3StackChain *chain) {
    size_t headLen = strlen(chain->head);
    size_t linkLen = strlen(chain->link);
    size_t tailLen = strlen(chain->tail);
    char *ret = malloc(headLen + linkLen * (size_t) chain->count +
                       tailLen + 1);
    char *cur = ret;
    int i;

    if (ret == NULL)
        return(NULL);
    memcpy(cur, chain->head, headLen);
    cur += headLen;
    for (i = 0; i < chain->count; i++) {
        memcpy(cur, chain->link, linkLen);
        cur += linkLen;
    }
    memcpy(cur, chain->tail, tailLen + 1);
    return(ret);
}

/* In the thread: compile and evaluate a chain, and record the error of
 * the evaluation */
static void
runChain(xp3StackResult *result) {
    char *str = buildChain(result->chain);
    xp3Expr *expr;
    xp3Error *err = NULL;
    xp3Sequence *seq;

    if (str == NULL)
        return;
    expr = xp3Compile(staticCtx, BAD_CAST str, &err);
    free(str);
    if (expr == NULL) {
        xp3ErrorFree(err);
        return;
    }
    result->compiled = 1;
    seq = xp3Evaluate(expr, dynamicCtx, &err);
    if (err != NULL)
        snprintf(result->evaluated, sizeof(result->evaluated), "%s",
                 (const char *) xp3ErrorCode(err));
    else if (seq == NULL)
        snprintf(result->evaluated, sizeof(result->evaluated), "no result");
    xp3FreeSequence(seq);
    xp3ErrorFree(err);
    xp3FreeExpr(expr);
}

/*
 * Evaluate str with ctx, and describe the result in out: its string
 * value, "error:CODE", or "" if it doesn't compile. Returns 0, or -1
 * if it didn't compile.
 */
static int
evaluateString(const char *str, xp3DynamicContext *ctx, char *out,
               size_t size) {
    xp3Expr *expr;
    xp3Error *err = NULL;
    xp3Sequence *seq;
    xmlChar *value;

    out[0] = 0;
    expr = xp3Compile(staticCtx, BAD_CAST str, &err);
    if (expr == NULL) {
        xp3ErrorFree(err);
        return(-1);
    }
    seq = xp3Evaluate(expr, ctx, &err);
    if (err != NULL) {
        snprintf(out, size, "error:%s", (const char *) xp3ErrorCode(err));
    } else {
        value = xp3SequenceStringValue(seq, 0);
        if (value != NULL)
            snprintf(out, size, "%s", (const char *) value);
        xmlFree(value);
    }
    xp3FreeSequence(seq);
    xp3ErrorFree(err);
    xp3FreeExpr(expr);
    return(0);
}

/* In the thread: evaluate the expression of a tree */
static void
runTree(xp3StackResult *result) {
    xp3DynamicContext *ctx = treeCtx;

    if (result->tree->highLimit)
        ctx = treeHighCtx;
    if (evaluateString(result->tree->expr, ctx, result->evaluated,
                       sizeof(result->evaluated)) == 0)
        result->compiled = 1;
}

/* fn:json-to-xml of a text levels deep, written back with
 * fn:xml-to-json: the length of the JSON text */
static int
evaluateJson(int levels, char *out, size_t size) {
    char str[160];

    snprintf(str, sizeof(str), "string-length(xml-to-json(json-to-xml("
             "string-join((1 to %d) ! '[') || string-join((1 to %d) ! "
             "']'))))", levels, levels);
    return(evaluateString(str, dynamicCtx, out, size));
}

/*
 * In the thread: find the deepest JSON text that fn:json-to-xml reads
 * and fn:xml-to-json writes back with the default limit, as runShape()
 * finds the deepest expression, and keep what it gives.
 */
static void
runDeepestJson(xp3StackResult *result) {
    char out[32];
    int good = 0;
    int bad = 1;

    result->levels = -1;
    for (;;) {
        if (evaluateJson(bad, out, sizeof(out)) < 0)
            return;
        if (strncmp(out, "error:", 6) == 0)
            break;
        good = bad;
        snprintf(result->evaluated, sizeof(result->evaluated), "%s", out);
        if (bad >= XP3_MAX_LEVELS)
            return;
        bad *= 2;
    }
    snprintf(result->deeper, sizeof(result->deeper), "%s", out);
    if (strcmp(out, "error:XPDY0130") != 0)
        return;
    while (bad - good > 1) {
        int middle = good + (bad - good) / 2;

        if (evaluateJson(middle, out, sizeof(out)) < 0)
            return;
        if (strncmp(out, "error:", 6) != 0) {
            good = middle;
            snprintf(result->evaluated, sizeof(result->evaluated), "%s",
                     out);
        } else if (strcmp(out, "error:XPDY0130") == 0) {
            bad = middle;
        } else {
            snprintf(result->deeper, sizeof(result->deeper), "%s", out);
            return;
        }
    }
    result->levels = good;
    result->compiled = 1;
}

/* In the thread: run a shape, a mix, a recursion, a chain or a tree */
static void
runResult(xp3StackResult *result) {
    if (result->recursion != NULL)
        runRecursion(result);
    else if (result->chain != NULL)
        runChain(result);
    else if (result->tree != NULL)
        runTree(result);
    else if (result->json)
        runDeepestJson(result);
    else
        runShape(result);
}

/*
 * Run a shape, mix, recursion or chain in a thread with a stack of
 * XP3_STACK_SIZE. Returns 0, or -1 if the thread couldn't be started.
 */
#ifdef _WIN32

static DWORD WINAPI
shapeThread(LPVOID arg) {
    runResult(arg);
    return(0);
}

static int
runInThread(xp3StackResult *result) {
    HANDLE thread;

    /* Without the flag, the size is only what is committed at first,
     * and the stack grows up to the executable's default */
    thread = CreateThread(NULL, XP3_STACK_SIZE, shapeThread, result,
                          STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if (thread == NULL)
        return(-1);
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
    return(0);
}

#elif defined(XP3_HAVE_PTHREAD)

static void *
shapeThread(void *arg) {
    runResult(arg);
    return(NULL);
}

static int
runInThread(xp3StackResult *result) {
    pthread_attr_t attr;
    pthread_t thread;
    int ret = -1;

    if (pthread_attr_init(&attr) != 0)
        return(-1);
    if ((pthread_attr_setstacksize(&attr, XP3_STACK_SIZE) == 0) &&
        (pthread_create(&thread, &attr, shapeThread, result) == 0)) {
        pthread_join(thread, NULL);
        ret = 0;
    }
    pthread_attr_destroy(&attr);
    return(ret);
}

#endif /* _WIN32 */

#endif /* XP3_STACK_THREADS */

/* A document of XP3_DOC_LEVELS elements a, each inside the one before.
 * Returns NULL if memory allocation failed. */
static xmlDocPtr
buildDocument(void) {
    xmlDocPtr doc = xmlNewDoc(BAD_CAST "1.0");
    xmlNodePtr node;
    int i;

    if (doc == NULL)
        return(NULL);
    node = xmlNewDocNode(doc, NULL, BAD_CAST "a", NULL);
    if (node == NULL) {
        xmlFreeDoc(doc);
        return(NULL);
    }
    xmlDocSetRootElement(doc, node);
    for (i = 1; i < XP3_DOC_LEVELS; i++) {
        node = xmlNewChild(node, NULL, BAD_CAST "a", NULL);
        if (node == NULL) {
            xmlFreeDoc(doc);
            return(NULL);
        }
    }
    return(doc);
}

/* A document of XP3_TREE_LEVELS fn:array elements, each inside the one
 * before. Returns NULL if memory allocation failed. */
static xmlDocPtr
buildTreeDocument(void) {
    xmlDocPtr doc = xmlNewDoc(BAD_CAST "1.0");
    xmlNodePtr node;
    xmlNsPtr ns;
    int i;

    if (doc == NULL)
        return(NULL);
    node = xmlNewDocNode(doc, NULL, BAD_CAST "array", NULL);
    if (node == NULL) {
        xmlFreeDoc(doc);
        return(NULL);
    }
    xmlDocSetRootElement(doc, node);
    ns = xmlNewNs(node, BAD_CAST "http://www.w3.org/2005/xpath-functions",
                  NULL);
    if (ns == NULL) {
        xmlFreeDoc(doc);
        return(NULL);
    }
    xmlSetNs(node, ns);
    for (i = 1; i < XP3_TREE_LEVELS; i++) {
        node = xmlNewChild(node, ns, BAD_CAST "array", NULL);
        if (node == NULL) {
            xmlFreeDoc(doc);
            return(NULL);
        }
    }
    return(doc);
}

/* The contexts of the trees: the context node at the root of treeDoc,
 * and the default limit or one above XP3_TREE_LEVELS */
static void
treeSetUp(void) {
    xmlNodePtr root;

    treeDoc = buildTreeDocument();
    treeCtx = xp3NewDynamicContext();
    treeHighCtx = xp3NewDynamicContext();
    if ((treeDoc == NULL) || (treeCtx == NULL) || (treeHighCtx == NULL)) {
        check(0, "tree contexts created");
        return;
    }
    root = xmlDocGetRootElement(treeDoc);
    check((xp3SetContextNode(treeCtx, root) == 0) &&
          (xp3SetContextNode(treeHighCtx, root) == 0) &&
          (xp3SetMaxDepth(treeHighCtx, 2 * XP3_TREE_LEVELS) == 0),
          "tree contexts set up");
}

static void
testSetUp(void) {
    const int64_t one = 1;
    xp3Sequence *value;

    stackDoc = buildDocument();
    staticCtx = xp3NewStaticContext();
    dynamicCtx = xp3NewDynamicContext();
    value = xp3NewIntegerSequence(&one, 1);
    check((stackDoc != NULL) && (staticCtx != NULL) &&
          (dynamicCtx != NULL) && (value != NULL), "contexts created");
    if (xp3TestFailures() > 0) {
        xp3FreeSequence(value);
        return;
    }
    check(xp3DeclareVariable(staticCtx, NULL, BAD_CAST "x") == 0,
          "$x declared");
    check((xp3DeclareNamespace(staticCtx, BAD_CAST "ex",
                               BAD_CAST "urn:example") == 0) &&
          (xp3RegisterFunction(staticCtx, BAD_CAST "ex:recurse($f, $n)", 0,
                               extRecurse, NULL, NULL) == 0) &&
          (xp3RegisterFunction(staticCtx, BAD_CAST "ex:call1($f, $x)", 0,
                               extCall1, NULL, NULL) == 0) &&
          (xp3RegisterFunction(staticCtx, BAD_CAST "ex:one() as xs:integer",
                               0, extOne, NULL, NULL) == 0),
          "extension functions registered");
    check(xp3SetContextNode(dynamicCtx,
                            xmlDocGetRootElement(stackDoc)) == 0,
          "context node set");
    check(xp3BindVariable(dynamicCtx, NULL, BAD_CAST "x", value) == 0,
          "$x bound");
    xp3FreeSequence(value);
    treeSetUp();
}

#ifdef XP3_STACK_THREADS

/* Run a shape or mix in a thread, and check what it found */
static void
checkDeepest(xp3StackResult *result, const char *name) {
    if (runInThread(result) < 0) {
        xp3TestFail("%s: no thread", name);
        return;
    }
    if (result->levels < 1) {
        xp3TestFail("%s: no depth found below the limit, then %s", name,
                    result->deeper);
        return;
    }
    if (!result->compiled) {
        xp3TestFail("%s: %d levels don't compile", name, result->levels);
        return;
    }
    if (result->evaluated[0] != 0)
        xp3TestFail("%s: %d levels raise %s", name, result->levels,
                    result->evaluated);
}

#endif /* XP3_STACK_THREADS */

static void
testDeepest(void) {
#ifdef XP3_STACK_THREADS
    size_t i;

    for (i = 0; i < XP3_SHAPE_COUNT; i++) {
        const xp3StackShape *shape = &xp3StackShapes[i];
        xp3StackResult result;

        memset(&result, 0, sizeof(result));
        result.shape = shape;
        checkDeepest(&result, shape->name);
    }
#else
    xp3TestSkip("threads are not available");
#endif
}

/* The deepest mixes compile and evaluate, and one level more raises
 * XPDY0130 while compiling */
static void
testMixes(void) {
#ifdef XP3_STACK_THREADS
    size_t i;

    for (i = 0; i < XP3_MIX_COUNT; i++) {
        const xp3StackMix *mix = &xp3StackMixes[i];
        xp3StackResult result;

        memset(&result, 0, sizeof(result));
        result.mix = mix;
        checkDeepest(&result, mix->name);
        if ((result.levels >= 1) && (result.byBound != mix->bound))
            xp3TestFail("%s: %d levels, then stopped by the %s", mix->name,
                        result.levels,
                        result.byBound ? "bound on the tree" :
                                         "parse limit");
    }
#else
    xp3TestSkip("threads are not available");
#endif
}

/* Recursion through function items stops with XPDY0130 */
static void
testRecursions(void) {
#ifdef XP3_STACK_THREADS
    size_t i;

    for (i = 0; i < XP3_RECURSION_COUNT; i++) {
        xp3StackResult result;

        memset(&result, 0, sizeof(result));
        result.recursion = xp3StackRecursions[i];
        if (runInThread(&result) < 0) {
            xp3TestFail("%s: no thread", result.recursion);
            continue;
        }
        if (!result.compiled)
            xp3TestFail("%s: doesn't compile", result.recursion);
        else if (strcmp(result.evaluated, "XPDY0130") != 0)
            xp3TestFail("%s: raises \"%s\"", result.recursion,
                        result.evaluated);
    }
#else
    xp3TestSkip("threads are not available");
#endif
}

/* Long chains of function items are made, typed and freed, and calls
 * through them stop with XPDY0130 */
static void
testChains(void) {
#ifdef XP3_STACK_THREADS
    size_t i;

    for (i = 0; i < XP3_CHAIN_COUNT; i++) {
        const xp3StackChain *chain = &xp3StackChains[i];
        xp3StackResult result;

        memset(&result, 0, sizeof(result));
        result.chain = chain;
        if (runInThread(&result) < 0) {
            xp3TestFail("%s: no thread", chain->name);
            continue;
        }
        if (!result.compiled)
            xp3TestFail("%s: doesn't compile", chain->name);
        else if (strcmp(result.evaluated, chain->expected) != 0)
            xp3TestFail("%s: raises \"%s\"", chain->name,
                        result.evaluated);
    }
#else
    xp3TestSkip("threads are not available");
#endif
}

/* Trees deeper than any expression are built, read and freed */
static void
testTrees(void) {
#ifdef XP3_STACK_THREADS
    size_t i;

    for (i = 0; i < XP3_TREE_COUNT; i++) {
        const xp3StackTree *tree = &xp3StackTrees[i];
        xp3StackResult result;

        memset(&result, 0, sizeof(result));
        result.tree = tree;
        if (runInThread(&result) < 0) {
            xp3TestFail("%s: no thread", tree->name);
            continue;
        }
        if (!result.compiled)
            xp3TestFail("%s: doesn't compile", tree->name);
        else if (strcmp(result.evaluated, tree->expected) != 0)
            xp3TestFail("%s: gives \"%s\"", tree->name, result.evaluated);
    }
#else
    xp3TestSkip("threads are not available");
#endif
}

/* fn:json-to-xml and fn:xml-to-json at the deepest nesting the default
 * limit accepts, and XPDY0130 one level deeper */
static void
testDeepestJson(void) {
#ifdef XP3_STACK_THREADS
    xp3StackResult result;
    char expected[32];

    memset(&result, 0, sizeof(result));
    result.json = 1;
    if (runInThread(&result) < 0) {
        xp3TestFail("deepest JSON text: no thread");
        return;
    }
    if (result.levels < 1) {
        xp3TestFail("deepest JSON text: none found below the limit, "
                    "then %s", result.deeper);
        return;
    }
    snprintf(expected, sizeof(expected), "%d", 2 * result.levels);
    if (!result.compiled || (strcmp(result.evaluated, expected) != 0))
        xp3TestFail("deepest JSON text: %d levels give \"%s\"",
                    result.levels, result.evaluated);
#else
    xp3TestSkip("threads are not available");
#endif
}

int
main(void) {
    /*
     * Write each line at once. When stdout is a pipe, as under meson
     * test, ctest and CI, the C library buffers it in blocks, and on
     * Windows a stack overflow ends the process without flushing them:
     * the log then stops several tests before the one that crashed,
     * and doesn't say which one it was.
     */
    setvbuf(stdout, NULL, _IONBF, 0);
    xmlInitParser();

    XP3_TEST_RUN(testSetUp);
    if (xp3TestFailures() == 0) {
        XP3_TEST_RUN(testDeepest);
        XP3_TEST_RUN(testMixes);
        XP3_TEST_RUN(testRecursions);
        XP3_TEST_RUN(testChains);
        XP3_TEST_RUN(testTrees);
        XP3_TEST_RUN(testDeepestJson);
    }

    xp3FreeDynamicContext(dynamicCtx);
    xp3FreeDynamicContext(treeCtx);
    xp3FreeDynamicContext(treeHighCtx);
    xp3FreeStaticContext(staticCtx);
    xmlFreeDoc(stackDoc);
    xmlFreeDoc(treeDoc);
    return(xp3TestDone());
}
