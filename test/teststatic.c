/*
 * teststatic.c: tests for static analysis and xp3Compile()
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <stdio.h>
#include <string.h>

#include <libxml/parser.h>
#include <libxml/xmlmemory.h>

#include <libxpath3/xpath3.h>
#include "private/xp3ast.h"
#include "private/xp3context.h"
#include "private/xp3func.h"
#include "private/xp3static.h"
#include "testalloc.h"
#include "testtap.h"

static void
check(int cond, const char *what) {
    xp3TestCheck(cond, what);
}

/* Namespace URIs, shortened in the expected trees below */
#define FN "Q{http://www.w3.org/2005/xpath-functions}"
#define XS "Q{http://www.w3.org/2001/XMLSchema}"
#define EX "Q{urn:example}"
#define DEF "Q{urn:default}"

/*
 * The context most tests use: prefix ex bound, a default element
 * namespace, and the variables $v and $ex:w declared.
 */
static xp3StaticContext *
testContext(xp3LanguageLevel level) {
    xp3StaticContext *ctx = xp3NewStaticContext();

    if ((ctx == NULL) ||
        (xp3SetStaticContextLanguageLevel(ctx, level) < 0) ||
        (xp3DeclareNamespace(ctx, BAD_CAST "ex",
                             BAD_CAST "urn:example") < 0) ||
        (xp3SetDefaultElementNamespace(ctx, BAD_CAST "urn:default") < 0) ||
        (xp3DeclareVariable(ctx, NULL, BAD_CAST "v") < 0) ||
        (xp3DeclareVariable(ctx, BAD_CAST "urn:example", BAD_CAST "w") < 0)) {
        xp3FreeStaticContext(ctx);
        return(NULL);
    }
    /* These tests are about analysis; testOptimize() covers folding */
    ctx->noOptimize = 1;
    return(ctx);
}

/* Compile and print the annotated tree, or NULL with *err set. */
static xmlChar *
compileToString(const xp3StaticContext *ctx, const char *expr,
                xp3Error **err) {
    xp3Expr *compiled = xp3Compile(ctx, BAD_CAST expr, err);
    xmlChar *ret;

    if (compiled == NULL)
        return(NULL);
    ret = xp3AstToString(compiled->ast->root);
    xp3FreeExpr(compiled);
    return(ret);
}

/*
 * Resolved names
 */

static const struct {
    const char *expr;
    const char *tree;
} treeCases[] = {
    /* Element names get the default namespace, attributes do not */
    { "a/@b/ex:c/@ex:d",
      "(path (step child (name " DEF "a)) (step attribute (name b)) "
      "(step child (name " EX "c)) (step attribute (name " EX "d)))" },
    { "Q{}a/Q{urn:x}b/*:c/ex:*/@*",
      "(path (step child (name a)) (step child (name Q{urn:x}b)) "
      "(step child (name *:c)) (step child (name " EX "*)) "
      "(step attribute (name *)))" },
    { "element(a)/attribute(b)",
      "(path (step child (kind element (name " DEF "a))) "
      "(step attribute (kind attribute (name b))))" },
    { "element(a, xs:untyped)",
      "(path (step child (kind element (name " DEF "a) "
      "(type (atomic " XS "untyped)))))" },

    /* Functions get the function namespace */
    { "true()", "(call " FN "true)" },
    { "fn:count(()), Q{" XP3_NS_FN "}empty(())",
      "(sequence (call " FN "count (empty)) (call " FN "empty (empty)))" },
    { "count#1", "(function-ref " FN "count#1)" },
    { "() => count()", "(arrow " FN "count (empty))" },

    /* Constructor functions become casts */
    { "xs:integer('1')",
      "(cast-as (string \"1\") (type ? (atomic " XS "integer)))" },
    { "'1' => xs:double()",
      "(cast-as (string \"1\") (type ? (atomic " XS "double)))" },
    /* ... except as function items, which keep their target type */
    { "xs:integer(?)",
      "(call " XS "integer constructor integer (placeholder))" },
    { "xs:date#1", "(function-ref " XS "date#1 constructor date)" },

    /* Types */
    { "1 instance of xs:integer*",
      "(instance-of (integer 1) (type * (atomic " XS "integer)))" },
    { "1 cast as xs:NMTOKENS",
      "(cast-as (integer 1) (type (atomic " XS "NMTOKENS)))" },
    { "1 instance of xs:numeric",
      "(instance-of (integer 1) (type (atomic " XS "numeric)))" },

    /* Variables */
    { "$v + $ex:w", "(binary + (var v) (var " EX "w))" },
    { "for $x in 1 return $x", "(for (bind x (integer 1)) (var x))" },

    /* The free variables of inline functions, by slot, each once: $x
     * is 0, $a 1 and the declared $v 2 */
    { "function($a) { $a }", "(function (param a) (var a))" },
    { "let $x := 1 return function($a) { $a + $x + $v + $x }",
      "(let (bind x (integer 1)) (function captures 0 2 (param a) "
      "(binary + (binary + (binary + (var a) (var x)) (var v)) "
      "(var x))))" },
    /* The outer function captures what the inner one does */
    { "let $x := 1, $y := 2 return function() { function($a) { $y + $a } }",
      "(let (bind x (integer 1)) (bind y (integer 2)) (function captures 1 "
      "(function captures 1 (param a) (binary + (var y) (var a)))))" },
    /* A parameter hides the variable of the same name */
    { "for $x in 1 return function($x) { $x }",
      "(for (bind x (integer 1)) (function (param x) (var x)))" }
};

static void
testTrees(void) {
    xp3StaticContext *ctx = testContext(XP3_XPATH_31);
    size_t i;

    for (i = 0; i < sizeof(treeCases) / sizeof(treeCases[0]); i++) {
        xp3Error *err = NULL;
        xmlChar *actual = compileToString(ctx, treeCases[i].expr, &err);
        char what[1024];

        snprintf(what, sizeof(what), "'%s': expected %s, got %s",
                 treeCases[i].expr, treeCases[i].tree,
                 actual ? (const char *) actual :
                 err ? (const char *) xp3ErrorMessage(err) : "NULL");
        check((actual != NULL) &&
              (strcmp((const char *) actual, treeCases[i].tree) == 0), what);
        xmlFree(actual);
        xp3ErrorFree(err);
    }
    xp3FreeStaticContext(ctx);
}

/*
 * The target type of a constructor function as a function item, read
 * from the node: the tree names only atomic types
 */
static const struct {
    const char *expr;
    int type;
} constructorCases[] = {
    { "xs:date#1",      XP3_TYPE_DATE },
    { "xs:integer(?)",  XP3_TYPE_INTEGER },
    { "xs:NMTOKENS#1",  XP3_SCHEMA_NMTOKENS },
    { "xs:numeric(?)",  XP3_SCHEMA_NUMERIC },
    { "xs:error#1",     XP3_SCHEMA_ERROR }
};

static void
testConstructorTypes(void) {
    xp3StaticContext *ctx = testContext(XP3_XPATH_31);
    size_t i;

    for (i = 0; i < sizeof(constructorCases) / sizeof(constructorCases[0]);
         i++) {
        xp3Expr *compiled = xp3Compile(ctx, BAD_CAST constructorCases[i].expr,
                                       NULL);
        const xp3AstNode *root = NULL;
        char what[256];

        if (compiled != NULL)
            root = compiled->ast->root;
        snprintf(what, sizeof(what), "'%s' keeps its target type %d",
                 constructorCases[i].expr, constructorCases[i].type);
        check((root != NULL) && (root->func == NULL) &&
              (root->flags & XP3_AST_CONSTRUCTOR) &&
              (root->op == constructorCases[i].type), what);
        xp3FreeExpr(compiled);
    }
    xp3FreeStaticContext(ctx);
}

/*
 * Static errors
 */

static const struct {
    xp3LanguageLevel level;
    const char *expr;
    const char *code;
    int column;
} errorCases[] = {
    /* Prefixes and variables */
    { XP3_XPATH_31, "p:a",                        "XPST0081", 1 },
    { XP3_XPATH_31, "1 + $p:x",                   "XPST0081", 5 },
    { XP3_XPATH_31, "$x",                         "XPST0008", 1 },
    { XP3_XPATH_31, "$ex:v",                      "XPST0008", 1 },
    { XP3_XPATH_31, "let $x := $x return 1",      "XPST0008", 11 },
    { XP3_XPATH_31, "(for $x in 1 return $x), $x", "XPST0008", 26 },
    { XP3_XPATH_31, "function($a) { $a }, $a",    "XPST0008", 22 },
    { XP3_XPATH_31, "Q{http://www.w3.org/2000/xmlns/}a",
                                                  "XQST0070", 1 },

    /* Functions */
    { XP3_XPATH_31, "foo()",                      "XPST0017", 1 },
    { XP3_XPATH_31, "ex:foo#2",                   "XPST0017", 1 },
    { XP3_XPATH_31, "substring('a')",             "XPST0017", 1 },
    /* An arrow is reported where its left side starts */
    { XP3_XPATH_31, "'a' => substring(1, 2, 3)",  "XPST0017", 1 },
    { XP3_XPATH_31, "concat#1",                   "XPST0017", 1 },
    { XP3_XPATH_31, "concat#99999999999999999999", "FOAR0002", 1 },
    { XP3_XPATH_31, "true#99999999999999999999",  "XPST0017", 1 },
    { XP3_XPATH_20, "has-children()",             "XPST0017", 1 },
    { XP3_XPATH_20, "function-name(1)",           "XPST0017", 1 },
    { XP3_XPATH_30, "map:size(1)",                "XPST0017", 1 },
    { XP3_XPATH_31, "xs:integer(1, 2)",           "XPST0017", 1 },
    { XP3_XPATH_31, "xs:NOTATION('a')",           "XPST0017", 1 },
    { XP3_XPATH_31, "xs:untyped('a')",            "XPST0017", 1 },
    { XP3_XPATH_20, "xs:NMTOKENS('a')",           "XPST0017", 1 },
    /* No signature of that name and arity (XPath 3.1, 3.1.6): types
     * that aren't instantiable have no constructor function (3.14.4),
     * and one takes one argument */
    { XP3_XPATH_31, "xs:NOTATION#1",              "XPST0017", 1 },
    { XP3_XPATH_31, "xs:anyAtomicType#1",         "XPST0017", 1 },
    { XP3_XPATH_31, "xs:anySimpleType#1",         "XPST0017", 1 },
    { XP3_XPATH_31, "xs:untyped#1",               "XPST0017", 1 },
    { XP3_XPATH_31, "xs:anyType#1",               "XPST0017", 1 },
    { XP3_XPATH_31, "xs:date#0",                  "XPST0017", 1 },
    { XP3_XPATH_31, "xs:date#2",                  "XPST0017", 1 },
    { XP3_XPATH_31, "xs:NOTATION(?)",             "XPST0017", 1 },
    { XP3_XPATH_31, "xs:date(?, ?)",              "XPST0017", 1 },
    { XP3_XPATH_31, "ex:date#1",                  "XPST0017", 1 },
    { XP3_XPATH_31, "ex:integer(?)",              "XPST0017", 1 },
    { XP3_XPATH_30, "xs:numeric#1",               "XPST0017", 1 },

    /* Types */
    { XP3_XPATH_31, "1 instance of xs:NMTOKENS",  "XPST0051", 15 },
    { XP3_XPATH_31, "1 instance of xs:foo",       "XPST0051", 15 },
    { XP3_XPATH_31, "1 treat as integer",         "XPST0051", 12 },
    { XP3_XPATH_30, "1 instance of xs:numeric",   "XPST0051", 15 },
    { XP3_XPATH_31, "() instance of map(xs:untyped, item())",
                                                  "XPST0051", 20 },
    { XP3_XPATH_31, "1 cast as xs:NOTATION",      "XPST0080", 11 },
    { XP3_XPATH_31, "1 cast as xs:anySimpleType", "XPST0080", 11 },
    { XP3_XPATH_31, "1 castable as xs:anyAtomicType", "XPST0080", 15 },
    { XP3_XPATH_31, "1 cast as xs:untyped",       "XQST0052", 11 },
    { XP3_XPATH_31, "1 cast as xs:foo",           "XQST0052", 11 },
    { XP3_XPATH_20, "1 cast as xs:NMTOKENS",      "XPST0051", 11 },
    { XP3_XPATH_20, "1 cast as xs:anySimpleType", "XPST0051", 11 },
    { XP3_XPATH_20, "1 cast as xs:anyAtomicType", "XPST0080", 11 },
    { XP3_XPATH_31, "element(a, foo)",            "XPST0008", 12 },
    { XP3_XPATH_31, "schema-element(a)",          "XPST0008", 16 },
    { XP3_XPATH_31, "schema-attribute(ex:a)",     "XPST0008", 18 },
    { XP3_XPATH_31, "schema-element(p:a)",        "XPST0081", 16 },

    /* Other */
    { XP3_XPATH_31, "namespace::a",               "XPST0010", 1 },
    { XP3_XPATH_31, "function($a, $a) { 1 }",     "XQST0039", 14 },
    { XP3_XPATH_31, "function($a, $Q{}a) { 1 }",  "XQST0039", 14 },

    /* Syntax errors come from the parser */
    { XP3_XPATH_31, "1 +",                        "XPST0003", 4 }
};

static void
testErrors(void) {
    size_t i;

    for (i = 0; i < sizeof(errorCases) / sizeof(errorCases[0]); i++) {
        xp3StaticContext *ctx = testContext(errorCases[i].level);
        xp3Error *err = NULL;
        xp3Expr *compiled;
        char what[1024];

        compiled = xp3Compile(ctx, BAD_CAST errorCases[i].expr, &err);
        snprintf(what, sizeof(what),
                 "'%s' (level %d): expected %s at %d, got %s at %d (%s)",
                 errorCases[i].expr, (int) errorCases[i].level,
                 errorCases[i].code, errorCases[i].column,
                 err ? (const char *) xp3ErrorCode(err) : "no error",
                 xp3ErrorColumn(err),
                 err ? (const char *) xp3ErrorMessage(err) : "");
        check((compiled == NULL) && (err != NULL) &&
              (strcmp((const char *) xp3ErrorCode(err),
                      errorCases[i].code) == 0) &&
              (xp3ErrorLine(err) == 1) &&
              (xp3ErrorColumn(err) == errorCases[i].column), what);
        xp3FreeExpr(compiled);
        xp3ErrorFree(err);
        xp3FreeStaticContext(ctx);
    }
}

/* Check the message of the error for expr. */
static void
expectMessage(xp3LanguageLevel level, const char *expr,
              const char *message) {
    xp3StaticContext *ctx = testContext(level);
    xp3Error *err = NULL;
    char what[512];

    xp3FreeExpr(xp3Compile(ctx, BAD_CAST expr, &err));
    snprintf(what, sizeof(what), "'%s': message \"%s\", expected \"%s\"",
             expr, err ? (const char *) xp3ErrorMessage(err) : "(none)",
             message);
    check((err != NULL) &&
          (strcmp((const char *) xp3ErrorMessage(err), message) == 0),
          what);
    xp3ErrorFree(err);
    xp3FreeStaticContext(ctx);
}

static void
testMessages(void) {
    expectMessage(XP3_XPATH_31, "p:a",
                  "namespace prefix 'p' in p:a is not declared");
    expectMessage(XP3_XPATH_31, "$x", "variable $x is not declared");
    expectMessage(XP3_XPATH_31, "foo()", "unknown function foo#0");
    expectMessage(XP3_XPATH_31, "Q{urn:x}foo#1",
                  "unknown function Q{urn:x}foo#1");
    expectMessage(XP3_XPATH_31, "substring('a')",
                  "function substring does not take 1 argument");
    expectMessage(XP3_XPATH_31, "fn:true(1, 2)",
                  "function fn:true does not take 2 arguments");
    expectMessage(XP3_XPATH_20, "has-children()",
                  "function has-children#0 is not available in XPath 2.0");
    expectMessage(XP3_XPATH_30, "fn:sort(())",
                  "function fn:sort#1 is not available in XPath 3.0");
    expectMessage(XP3_XPATH_31, "xs:integer()",
                  "the constructor function xs:integer takes one "
                  "argument, not 0");
    expectMessage(XP3_XPATH_31, "xs:untyped('a')",
                  "xs:untyped has no constructor function");
    expectMessage(XP3_XPATH_31, "xs:NOTATION#1",
                  "xs:NOTATION has no constructor function");
    expectMessage(XP3_XPATH_31, "xs:date#2",
                  "the constructor function xs:date takes one "
                  "argument, not 2");
    expectMessage(XP3_XPATH_31, "ex:date#1", "unknown function ex:date#1");
    expectMessage(XP3_XPATH_31, "concat#99999999999999999999",
                  "the arity of concat is too large");
    expectMessage(XP3_XPATH_31, "1 instance of foo",
                  "unknown type foo");
    expectMessage(XP3_XPATH_31, "1 instance of xs:IDREFS",
                  "xs:IDREFS is not an atomic type");
    expectMessage(XP3_XPATH_31, "1 cast as xs:anyType",
                  "cannot cast to xs:anyType");
    expectMessage(XP3_XPATH_31, "1 cast as xs:NOTATION",
                  "cannot cast to the abstract type xs:NOTATION");
    expectMessage(XP3_XPATH_31, "schema-element(a)",
                  "no element declaration for a");
    expectMessage(XP3_XPATH_31, "schema-attribute(a)",
                  "no attribute declaration for a");
    expectMessage(XP3_XPATH_31, "function($a, $a) { 1 }",
                  "duplicate parameter $a");
    expectMessage(XP3_XPATH_31, "Q{http://www.w3.org/2000/xmlns/}a",
                  "Q{http://www.w3.org/2000/xmlns/}a is in the namespace "
                  "http://www.w3.org/2000/xmlns/, which is reserved");
}

/*
 * Variables and slots
 */

/* Append "name=slot" of every variable node, in document order. */
static void
describeSlots(const xp3AstNode *node, char *out, size_t size) {
    const xp3AstNode *child;

    if ((node->kind == XP3_AST_VARREF) || (node->kind == XP3_AST_BINDING) ||
        (node->kind == XP3_AST_PARAM)) {
        size_t len = strlen(out);

        snprintf(out + len, size - len, "%s%s%s=%d", (len > 0) ? " " : "",
                 (node->kind == XP3_AST_VARREF) ? "$" : "",
                 (const char *) node->text, node->op);
    }
    for (child = node->first; child != NULL; child = child->next)
        describeSlots(child, out, size);
}

static const struct {
    const char *expr;
    const char *slots;
    int slotCount;
} slotCases[] = {
    /* Listed in document order, a binding before its expression */
    { "for $x in 1, $y in $x return $x + $y",
      "x=0 y=1 $x=0 $x=0 $y=1", 2 },
    /* An inner binding of the same name shadows the outer one */
    { "let $x := 1 return let $x := $x return $x",
      "x=0 x=1 $x=0 $x=1", 2 },
    { "some $x in 1 satisfies every $y in $x satisfies $y",
      "x=0 y=1 $x=0 $y=1", 2 },
    /* Parameters, and a closure over a declared variable */
    { "function($a, $b) { $a + $v }", "a=0 b=1 $a=0 $v=2", 3 },
    /* Declared variables get one slot each, at their first use */
    { "$v, $ex:w, $v, $Q{urn:example}w", "$v=0 $w=1 $v=0 $w=1", 2 }
};

static void
testSlots(void) {
    xp3StaticContext *ctx = testContext(XP3_XPATH_31);
    size_t i;

    for (i = 0; i < sizeof(slotCases) / sizeof(slotCases[0]); i++) {
        xp3Expr *compiled = xp3Compile(ctx, BAD_CAST slotCases[i].expr,
                                       NULL);
        char actual[256] = "";
        char what[512];

        if (compiled != NULL)
            describeSlots(compiled->ast->root, actual, sizeof(actual));
        snprintf(what, sizeof(what), "'%s': slots %s, expected %s",
                 slotCases[i].expr, actual, slotCases[i].slots);
        check((compiled != NULL) &&
              (strcmp(actual, slotCases[i].slots) == 0) &&
              (compiled->slotCount == slotCases[i].slotCount), what);
        xp3FreeExpr(compiled);
    }
    xp3FreeStaticContext(ctx);
}

static void
testDeclaredVariables(void) {
    xp3StaticContext *ctx = testContext(XP3_XPATH_31);
    xp3Expr *compiled;

    compiled = xp3Compile(ctx, BAD_CAST "$ex:w + $v + $ex:w", NULL);
    check((compiled != NULL) && (compiled->variableCount == 2) &&
          xmlStrEqual(compiled->variables[0].uri, BAD_CAST "urn:example") &&
          xmlStrEqual(compiled->variables[0].localName, BAD_CAST "w") &&
          (compiled->variables[0].slot == 0) &&
          (compiled->variables[1].uri == NULL) &&
          xmlStrEqual(compiled->variables[1].localName, BAD_CAST "v") &&
          (compiled->variables[1].slot == 1) &&
          (compiled->level == XP3_XPATH_31),
          "declared variables in order of first use");
    xp3FreeExpr(compiled);

    compiled = xp3Compile(ctx, BAD_CAST "for $v in 1 return $v", NULL);
    check((compiled != NULL) && (compiled->variableCount == 0) &&
          (compiled->variables == NULL),
          "a range variable hides a declared one");
    xp3FreeExpr(compiled);

    /* Declaring again, also with "" for no namespace, changes nothing */
    check(xp3DeclareVariable(ctx, BAD_CAST "", BAD_CAST "v") == 0,
          "declare again");
    check(xp3DeclareVariable(ctx, BAD_CAST "", BAD_CAST "u") == 0,
          "declare with an empty URI");
    compiled = xp3Compile(ctx, BAD_CAST "$u", NULL);
    check(compiled != NULL, "empty URI means no namespace");
    xp3FreeExpr(compiled);

    check(xp3DeclareVariable(NULL, NULL, BAD_CAST "v") < 0, "NULL context");
    check(xp3DeclareVariable(ctx, NULL, NULL) < 0, "NULL name");
    check(xp3DeclareVariable(ctx, NULL, BAD_CAST "1x") < 0, "invalid name");
    check(xp3DeclareVariable(ctx, NULL, BAD_CAST "a:b") < 0,
          "prefixed name");
    check(!xp3StaticContextHasVariable(NULL, NULL, BAD_CAST "v"),
          "no variables without a context");
    xp3FreeStaticContext(ctx);
}

/*
 * The API
 */

static void
testApi(void) {
    xp3StaticContext *ctx = testContext(XP3_XPATH_31);
    xp3Error *err = NULL;
    xp3Expr *compiled;
    xmlChar *tree;

    /* Without a context: the predeclared prefixes, nothing else */
    compiled = xp3Compile(NULL, BAD_CAST "fn:true() and math:pi() > 3", &err);
    check((compiled != NULL) && (err == NULL) &&
          (compiled->level == XP3_XPATH_31), "NULL context");
    xp3FreeExpr(compiled);
    compiled = xp3Compile(NULL, BAD_CAST "$v", &err);
    check((compiled == NULL) && (err != NULL), "no variables without context");
    xp3ErrorFree(err);
    check(xmlStrEqual(xp3StaticContextLookupNs(NULL, BAD_CAST "xs"),
                      BAD_CAST XP3_NS_XS) &&
          (xp3StaticContextLookupNs(NULL, BAD_CAST "ex") == NULL) &&
          (xp3StaticContextLookupNs(NULL, NULL) == NULL),
          "predeclared prefixes without a context");

    check(xp3Compile(ctx, BAD_CAST "p:a", NULL) == NULL,
          "error without an error pointer");
    compiled = xp3Compile(ctx, NULL, &err);
    check((compiled == NULL) && (err != NULL) &&
          (strcmp((const char *) xp3ErrorCode(err), "XPST0003") == 0),
          "NULL expression is empty");
    xp3ErrorFree(err);
    xp3FreeExpr(NULL);

    /* The compiled expression does not depend on the context */
    compiled = xp3Compile(ctx, BAD_CAST "ex:a/b, $ex:w, math:pi()", NULL);
    xp3FreeStaticContext(ctx);
    tree = (compiled != NULL) ? xp3AstToString(compiled->ast->root) : NULL;
    check((tree != NULL) &&
          (strcmp((const char *) tree,
                  "(sequence (path (step child (name " EX "a)) "
                  "(step child (name " DEF "b))) (var " EX "w) "
                  "(call Q{" XP3_NS_MATH "}pi))") == 0),
          "names survive freeing the context");
    xmlFree(tree);
    xp3FreeExpr(compiled);

    /* The default element namespace can be removed again */
    ctx = testContext(XP3_XPATH_31);
    check(xp3SetDefaultElementNamespace(ctx, BAD_CAST "") == 0,
          "remove the default namespace");
    tree = compileToString(ctx, "a", NULL);
    check((tree != NULL) &&
          (strcmp((const char *) tree, "(path (step child (name a)))") == 0),
          "no default namespace");
    xmlFree(tree);
    check(xp3SetDefaultElementNamespace(NULL, NULL) < 0, "NULL context");

    /* A constructor function item for xs:QName casts strings when it
     * is called, with the namespaces of the static context (F&O 3.1,
     * 18.2) */
    compiled = xp3Compile(ctx, BAD_CAST "xs:QName#1, xs:QName(?)", NULL);
    check((compiled != NULL) && (compiled->namespaces != NULL),
          "xs:QName#1 keeps the namespaces");
    xp3FreeExpr(compiled);
    compiled = xp3Compile(ctx, BAD_CAST "xs:integer#1, xs:date(?)", NULL);
    check((compiled != NULL) && (compiled->namespaces == NULL),
          "other constructor function items don't");
    xp3FreeExpr(compiled);
    xp3FreeStaticContext(ctx);
}

/*
 * Allocation failures
 */

/*
 * An expression that uses more than XP3_URI_CACHE namespaces from the
 * context, more than 16 variables at once, declared variables and a
 * constructor function.
 */
static const char largeExpr[] =
    "for $a in 1, $b in 2, $c in 3, $d in 4, $e in 5, $f in 6, $g in 7, "
    "$h in 8, $i in 9, $j in 10, $k in 11, $l in 12, $m in 13, $n in 14, "
    "$o in 15, $p in 16, $q in 17 return "
    "(xs:integer($q), ex:a/@xml:lang, b, err:c, xsi:d, fn:true(), "
    "math:pi(), map:size(map{}), array:size([]), $v, $ex:w, $v)";

/* Folding with errors, a range, pruning, a rewritten path and calls */
static const char foldExpr[] =
    "for $i in 1 to 3 return $i * 2, if (0) then 1 div 0 else 1, "
    "//x[@id = 'a']/y, (1 to 5)[. > 3], $v and 0, if (1 to 1) then 2 "
    "else 3, -(1.5e-2 + 4 idiv 2 mod 3) * (1, 2)[. castable as xs:double], "
    "count((1, 2)) + 1, (1, 2) ! (. * 2), 'a' || 'b', reverse((1, 'x')), "
    "subsequence(1 to 9, 3, 2), exactly-one(()), position()";

/*
 * Compile with each allocation failing in turn: compiling must then
 * fail with NO_MEMORY, never hide the failure, and succeed completely
 * once nothing fails.
 */
static void
allocationFailures(int optimizing, const char *expr) {
    xp3StaticContext *ctx = testContext(XP3_XPATH_31);
    xmlChar *expected;
    int i;

    if (ctx == NULL) {
        check(0, "context for allocation failures");
        return;
    }
    ctx->noOptimize = !optimizing;
    expected = compileToString(ctx, expr, NULL);
    check(expected != NULL, "reference tree compiled");

    if (!xp3TestAllocInstall()) {
        xp3TestSkip("this libxml2 ignores xmlMemSetup()");
        xp3TestAllocRestore();
        xmlFree(expected);
        xp3FreeStaticContext(ctx);
        return;
    }
    for (i = 0; i < 5000; i++) {
        xp3Error *err = NULL;
        xmlChar *actual;

        xp3TestAllocFailAt(i);
        actual = compileToString(ctx, expr, &err);
        if (!xp3TestAllocFailed()) {
            check((actual != NULL) && (expected != NULL) &&
                  xmlStrEqual(actual, expected),
                  "tree complete after allocation failures");
            xp3TestAllocFailAt(-1);
            xmlFree(actual);
            xp3ErrorFree(err);
            break;
        }
        xp3TestAllocFailAt(-1);
        /* A failure while printing leaves no error, only NULL */
        check(actual == NULL, "failed run returns no tree");
        check((err == NULL) ||
              (strcmp((const char *) xp3ErrorCode(err), "NO_MEMORY") == 0),
              "failed run reports NO_MEMORY");
        xmlFree(actual);
        xp3ErrorFree(err);
    }
    check((i > 0) && (i < 5000), "allocation failure points exercised");

    /* Running out of memory while reporting a static error */
    for (i = 0; i < 1000; i++) {
        xp3Error *err = NULL;
        xp3Expr *compiled;

        xp3TestAllocFailAt(i);
        compiled = xp3Compile(ctx, BAD_CAST "1 + $undeclared", &err);
        if (!xp3TestAllocFailed()) {
            check((compiled == NULL) && (err != NULL) &&
                  (strcmp((const char *) xp3ErrorCode(err), "XPST0008") == 0),
                  "static error after allocation failures");
            xp3TestAllocFailAt(-1);
            xp3ErrorFree(err);
            break;
        }
        xp3TestAllocFailAt(-1);
        check((compiled == NULL) && (err != NULL) &&
              ((strcmp((const char *) xp3ErrorCode(err), "NO_MEMORY") == 0) ||
               (strcmp((const char *) xp3ErrorCode(err), "XPST0008") == 0)),
              "failed run reports NO_MEMORY or the static error");
        xp3ErrorFree(err);
    }
    check((i > 0) && (i < 1000), "error allocation failure points");
    xp3TestAllocRestore();
    xmlFree(expected);
    xp3FreeStaticContext(ctx);
}

static void
testAllocationFailures(void) {
    allocationFailures(0, largeExpr);
    allocationFailures(1, largeExpr);
    allocationFailures(1, foldExpr);
}

/*
 * Optimizing: constant folding, pruning, path order and rewrites
 */

static const struct {
    const char *expr;
    const char *tree;
} optimizeCases[] = {
    /* Folding */
    { "1", "(constant integer:1)" },
    { "1 + 2", "(constant integer:3)" },
    { "(1, 'a', 2.5)", "(constant integer:1 string:a decimal:2.5)" },
    { "(1, ())", "(constant integer:1)" },
    { "()", "(empty)" },
    { "1 to 1000000", "(constant integer:1..1000000)" },
    { "(1 to 5)[. > 3]", "(constant integer:4 integer:5)" },
    { "for $i in 1 to 3 return $i * 2",
      "(constant integer:2 integer:4 integer:6)" },
    { "for $x in 1 return (for $y in 2 return $x + $y)",
      "(constant integer:3)" },
    { "'12' cast as xs:integer", "(constant integer:12)" },
    { "1 instance of xs:integer", "(constant boolean:true)" },
    { "if (0) then 1 div 0 else 1", "(constant integer:1)" },

    /* Not closed: only the closed parts fold */
    { "$v + 1", "(binary + (var v) (constant integer:1))" },
    { ". + 1", "(binary + (context) (constant integer:1))" },
    { "for $i in 1 to 3 return $v",
      "(for (bind i (constant integer:1..3)) (var v))" },
    { "let $a := 1 return $a + $v",
      "(let (bind a (constant integer:1)) (binary + (var a) (var v)))" },
    { "for $x in $v return (for $y in 2 return $y)",
      "(for (bind x (var v)) (constant integer:2))" },
    { "for $x in $v return (for $y in 2 return $x + $y)",
      "(for (bind x (var v)) (for (bind y (constant integer:2)) "
      "(binary + (var x) (var y))))" },

    /* Calls fold if the function is implemented and needs nothing from
     * the context: not the focus-dependent, context-dependent,
     * nondeterministic or higher-order ones */
    { "count(1 + 1)", "(constant integer:1)" },
    { "not(1 = 2), exists(())", "(constant boolean:true boolean:false)" },
    { "(1, 2, 3) => subsequence(2)", "(constant integer:2 integer:3)" },
    { "count($v)",
      "(call Q{http://www.w3.org/2005/xpath-functions}count (var v))" },
    { "analyze-string('', 'a' || 'b')",
      "(call Q{http://www.w3.org/2005/xpath-functions}analyze-string "
      "(constant string:) (constant string:ab))" },
    { "upper-case('a' || 'b'), normalize-unicode('A\xcc\x8a', 'nfd')",
      "(constant string:AB string:A\xcc\x8a)" },
    /* Regular expressions compile while folding; an invalid one is a
     * dynamic error, so its call stays */
    { "matches('abc', 'B', 'i'), replace('abc', '(b)', '[$1]'), "
      "tokenize('a,b', ',')",
      "(constant boolean:true string:a[b]c string:a string:b)" },
    { "matches('a', '(')",
      "(call Q{http://www.w3.org/2005/xpath-functions}matches "
      "(constant string:a) (constant string:())" },
    { "tokenize('a', 'a*')",
      "(call Q{http://www.w3.org/2005/xpath-functions}tokenize "
      "(constant string:a) (constant string:a*))" },
    { "position()",
      "(call Q{http://www.w3.org/2005/xpath-functions}position)" },
    { "string()", "(call Q{http://www.w3.org/2005/xpath-functions}string)" },
    { "error((), 'a' || 'b')",
      "(call Q{http://www.w3.org/2005/xpath-functions}error (empty) "
      "(constant string:ab))" },
    { "exactly-one(())",
      "(call Q{http://www.w3.org/2005/xpath-functions}exactly-one "
      "(empty))" },
    /* Calls with a collation are context-dependent, through the
     * default collation, so they stay calls also with constant
     * arguments and the URI given */
    { "contains('ab', 'a')",
      "(call Q{http://www.w3.org/2005/xpath-functions}contains "
      "(constant string:ab) (constant string:a))" },
    { "compare('a', 'b', "
      "'http://www.w3.org/2005/xpath-functions/collation/codepoint')",
      "(call Q{http://www.w3.org/2005/xpath-functions}compare "
      "(constant string:a) (constant string:b) (constant "
      "string:http://www.w3.org/2005/xpath-functions/collation/codepoint))" },
    { "default-collation()",
      "(call Q{http://www.w3.org/2005/xpath-functions}default-collation)" },
    { "compare('a', 'b', default-collation())",
      "(call Q{http://www.w3.org/2005/xpath-functions}compare "
      "(constant string:a) (constant string:b) "
      "(call Q{http://www.w3.org/2005/xpath-functions}default-collation))" },
    { "distinct-values((1, 1))",
      "(call Q{http://www.w3.org/2005/xpath-functions}distinct-values "
      "(constant integer:1 integer:1))" },
    { "index-of((1, 2), 1)",
      "(call Q{http://www.w3.org/2005/xpath-functions}index-of "
      "(constant integer:1 integer:2) (constant integer:1))" },
    { "deep-equal(1, 1)",
      "(call Q{http://www.w3.org/2005/xpath-functions}deep-equal "
      "(constant integer:1) (constant integer:1))" },
    { "min((1, 2))",
      "(call Q{http://www.w3.org/2005/xpath-functions}min "
      "(constant integer:1 integer:2))" },
    { "max(('a', 'b'))",
      "(call Q{http://www.w3.org/2005/xpath-functions}max "
      "(constant string:a string:b))" },
    { "subsequence(?, 1)",
      "(call Q{http://www.w3.org/2005/xpath-functions}subsequence "
      "(placeholder) (constant integer:1))" },
    { "(1, 2)[position() = last()]",
      "(filter (constant integer:1 integer:2) (predicate (binary = "
      "(call Q{http://www.w3.org/2005/xpath-functions}position) "
      "(call Q{http://www.w3.org/2005/xpath-functions}last))))" },

    /* ! gives its right side a focus of its own */
    { "(1, 2) ! (. + 1)", "(constant integer:2 integer:3)" },
    /* A focus-dependent call is never folded, not even with an inner
     * focus */
    { "(1 to 3) ! position()",
      "(binary ! (constant integer:1..3) "
      "(call Q{http://www.w3.org/2005/xpath-functions}position))" },
    { ". ! 1", "(binary ! (context) (constant integer:1))" },
    { "$v ! .", "(binary ! (var v) (context))" },

    /* Errors stay for evaluation to raise */
    { "1 div 0", "(binary div (constant integer:1) (constant integer:0))" },
    { "(1, 2) + 1", "(binary + (constant integer:1 integer:2) "
      "(constant integer:1))" },
    { "'a' cast as xs:integer", "(cast-as (constant string:a) "
      "(type (atomic Q{http://www.w3.org/2001/XMLSchema}integer)))" },

    /* Pruning */
    { "if (1) then $v else 2", "(var v)" },
    { "if (0) then $v else 2", "(constant integer:2)" },
    { "if ($v) then 1 + 1 else 3",
      "(if (var v) (constant integer:2) (constant integer:3))" },
    { "if ((1, 2)) then $v else 2",
      "(if (constant integer:1 integer:2) (var v) (constant integer:2))" },
    /* A branch not taken goes with its errors, also those a call
     * raises */
    { "if (false()) then error() else 1", "(constant integer:1)" },
    { "if (true()) then 1 else exactly-one(())", "(constant integer:1)" },
    { "$v and 0", "(constant boolean:false)" },
    { "0 and $v", "(constant boolean:false)" },
    { "$v or 'x'", "(constant boolean:true)" },
    { "$v and 1", "(binary and (var v) (constant integer:1))" },
    { "$v or ''", "(binary or (var v) (constant string:))" },

    /* Path order and the rewrite */
    { "/a/b", "(path root (step child sorted (name a)) "
      "(step child sorted (name b)))" },
    { "a/b", "(path (step child (name a)) (step child sorted (name b)))" },
    { "a/@b", "(path (step child (name a)) "
      "(step attribute sorted (name b)))" },
    { "a//b", "(path (step child (name a)) "
      "(step descendant sorted (name b)))" },
    { "//x", "(path root (step descendant sorted (name x)))" },
    { "//x[@id]", "(path root (step descendant sorted (name x) "
      "(predicate (path (step attribute (name id))))))" },
    { "//x[@id = 'a']/y",
      "(path root (step descendant sorted (name x) (predicate "
      "(binary = (path (step attribute (name id))) (constant string:a)))) "
      "(step child (name y)))" },
    { "//x[1]", "(path root (step descendant-or-self sorted (kind node)) "
      "(step child (name x) (predicate (constant integer:1))))" },
    { "//x[$v]", "(path root (step descendant-or-self sorted (kind node)) "
      "(step child (name x) (predicate (var v))))" },
    /* Boolean predicates that read the position aren't rewritten, since
     * position() = 1 picks the first x child of each node, not the
     * first x descendant */
    { "//x[position() = 1]",
      "(path root (step descendant-or-self sorted (kind node)) "
      "(step child (name x) (predicate (binary = (call "
      "Q{http://www.w3.org/2005/xpath-functions}position) "
      "(constant integer:1)))))" },
    { "//x[last() = position()]",
      "(path root (step descendant-or-self sorted (kind node)) "
      "(step child (name x) (predicate (binary = (call "
      "Q{http://www.w3.org/2005/xpath-functions}last) (call "
      "Q{http://www.w3.org/2005/xpath-functions}position)))))" },
    { "//x[some $p in position() satisfies $p = 1]",
      "(path root (step descendant-or-self sorted (kind node)) "
      "(step child (name x) (predicate (some (bind p (call "
      "Q{http://www.w3.org/2005/xpath-functions}position)) "
      "(binary = (var p) (constant integer:1))))))" },
    { "//x[y[last()]]",
      "(path root (step descendant-or-self sorted (kind node)) "
      "(step child (name x) (predicate (path (step child (name y) "
      "(predicate (call Q{http://www.w3.org/2005/xpath-functions}last))"
      ")))))" },
    /* So are predicates whose function returns a boolean or nodes */
    { "//x[not(@id)]",
      "(path root (step descendant sorted (name x) (predicate (call "
      "Q{http://www.w3.org/2005/xpath-functions}not "
      "(path (step attribute (name id)))))))" },
    { "//x[count(y)]",
      "(path root (step descendant-or-self sorted (kind node)) "
      "(step child (name x) (predicate (call "
      "Q{http://www.w3.org/2005/xpath-functions}count "
      "(path (step child (name y)))))))" },
    /* Other focus-dependent functions only read the context item */
    { "//x[name() = 'x']",
      "(path root (step descendant sorted (name x) (predicate (binary = "
      "(call Q{http://www.w3.org/2005/xpath-functions}name) "
      "(constant string:x)))))" },
    { "//@x", "(path root (step descendant-or-self sorted (kind node)) "
      "(step attribute (name x)))" },
    { "a/..", "(path (step child (name a)) (step parent (kind node)))" },
    { "a/self::b",
      "(path (step child (name a)) (step self sorted (name b)))" },
    { "//x[. instance of element()]",
      "(path root (step descendant sorted (name x) (predicate (instance-of "
      "(context) (type (kind element))))))" },
    { "$v/a/b", "(path (var v) (step child (name a)) (step child (name b)))" },
    { ".//x", "(path (context) (step descendant (name x)))" },
    { "(a, b)/c", "(path (sequence (path (step child (name a))) "
      "(path (step child (name b)))) (step child (name c)))" },
    { "/a/following-sibling::b",
      "(path root (step child sorted (name a)) "
      "(step following-sibling (name b)))" },
};

/* Boolean predicates that read the position in other ways */
static const char *const positionalCases[] = {
    "//x[some $f in position#0 satisfies $f() = 1]",
    "//x[some $f in fn:last#0 satisfies $f() = 1]",
    "//x[function-lookup(xs:QName('fn:position'), 0)() = 1]",
    "//x[function-lookup#2(xs:QName('fn:last'), 0)() = 1]",
    "//x[(position() => string()) = '1']",
    "//x[. = position()]"
};

/* A context that optimizes, with $v declared */
static xp3StaticContext *
optimizingContext(void) {
    xp3StaticContext *ctx = xp3NewStaticContext();

    if ((ctx == NULL) || (xp3DeclareVariable(ctx, NULL, BAD_CAST "v") < 0)) {
        xp3FreeStaticContext(ctx);
        return(NULL);
    }
    return(ctx);
}

static void
testOptimize(void) {
    xp3StaticContext *ctx = optimizingContext();
    xp3Error *err = NULL;
    xp3Expr *compiled;
    size_t i;

    if (ctx == NULL) {
        check(0, "optimizing context created");
        return;
    }
    for (i = 0; i < sizeof(optimizeCases) / sizeof(optimizeCases[0]); i++) {
        xmlChar *tree = compileToString(ctx, optimizeCases[i].expr, &err);

        if ((tree == NULL) ||
            !xmlStrEqual(tree, BAD_CAST optimizeCases[i].tree)) {
            xp3TestFail("'%s': expected %s, got %s",
                        optimizeCases[i].expr, optimizeCases[i].tree,
                        (tree != NULL) ? (const char *) tree :
                        (const char *) xp3ErrorCode(err));
        }
        xmlFree(tree);
        xp3ErrorFree(err);
        err = NULL;
    }

    /* Position read through a function item or an arrow: //x stays
     * descendant-or-self::node()/child::x */
    for (i = 0; i < sizeof(positionalCases) / sizeof(positionalCases[0]);
         i++) {
        xmlChar *tree = compileToString(ctx, positionalCases[i], &err);
        const char *kept = "(path root (step descendant-or-self sorted "
                           "(kind node)) (step child (name x) ";

        if ((tree == NULL) ||
            (xmlStrncmp(tree, BAD_CAST kept, (int) strlen(kept)) != 0)) {
            xp3TestFail("'%s' was rewritten: %s",
                        positionalCases[i],
                        (tree != NULL) ? (const char *) tree :
                        (const char *) xp3ErrorCode(err));
        }
        xmlFree(tree);
        xp3ErrorFree(err);
        err = NULL;
    }

    /* Folds that would take too long or build too much are left */
    compiled = xp3Compile(ctx, BAD_CAST "(1 to 20000)[. > 0]", NULL);
    check((compiled != NULL) &&
          (compiled->ast->root->kind == XP3_AST_FILTER),
          "a fold with too many items is left");
    xp3FreeExpr(compiled);
    compiled = xp3Compile(ctx, BAD_CAST "(1 to 200)[(1 to 200)[. > 0] = .]",
                          NULL);
    check((compiled != NULL) &&
          (compiled->ast->root->kind == XP3_AST_FILTER),
          "a fold with too many steps is left");
    xp3FreeExpr(compiled);

    /* Without optimizing, nothing changes */
    ctx->noOptimize = 1;
    compiled = xp3Compile(ctx, BAD_CAST "1 + 2", NULL);
    check((compiled != NULL) &&
          (compiled->ast->root->kind == XP3_AST_BINARY) &&
          (compiled->constantCount == 0), "optimizing can be turned off");
    xp3FreeExpr(compiled);
    xp3FreeStaticContext(ctx);
}

/*
 * Many closed subexpressions that fail to fold, each nearly at the
 * budget: the total budget keeps compiling fast.
 */
static void
testFoldBudget(void) {
    size_t parts = 300;
    const char *part = "(1 to 9000)[. > 0][9000] div 0, ";
    size_t size = strlen(part) * parts + 8;
    char *expr = xmlMalloc(size);
    xp3Expr *compiled;
    size_t used = 0;
    size_t i;

    if (expr == NULL) {
        check(0, "budget expression allocated");
        return;
    }
    used += (size_t) snprintf(expr + used, size - used, "(");
    for (i = 0; i < parts; i++)
        used += (size_t) snprintf(expr + used, size - used, "%s", part);
    snprintf(expr + used, size - used, "1)");
    compiled = xp3Compile(NULL, BAD_CAST expr, NULL);
    check(compiled != NULL, "many failing folds still compile");
    xp3FreeExpr(compiled);
    xmlFree(expr);
}

/* An expression of a head, a part repeated count times with a
 * separator between, and a tail; free it with xmlFree() */
static char *
repeatExpr(const char *head, const char *part, const char *separator,
           size_t count, const char *tail) {
    size_t size = strlen(head) + (strlen(part) + strlen(separator)) * count +
                  strlen(tail) + 1;
    char *expr = xmlMalloc(size);
    size_t used;
    size_t i;

    if (expr == NULL)
        return(NULL);
    used = (size_t) snprintf(expr, size, "%s", head);
    for (i = 0; i < count; i++)
        used += (size_t) snprintf(expr + used, size - used, "%s%s",
                                  (i > 0) ? separator : "", part);
    snprintf(expr + used, size - used, "%s", tail);
    return(expr);
}

/* Compile an expression of repeated parts and check the kind of its
 * root */
static void
checkFoldSize(const char *head, const char *part, size_t count,
              const char *tail, xp3AstKind kind, const char *what) {
    char *expr = repeatExpr(head, part, "", count, tail);
    xp3Expr *compiled = NULL;

    if (expr != NULL)
        compiled = xp3Compile(NULL, BAD_CAST expr, NULL);
    check((compiled != NULL) && (compiled->ast->root->kind == kind), what);
    xp3FreeExpr(compiled);
    xmlFree(expr);
}

/*
 * Folds whose values are too large are left: 64 KB of strings or
 * decimal digits in one fold, 1 MB for all of an expression. The
 * limit is checked while folding, so a fold stops at the first value
 * too large, and evaluating still gives the value.
 */
static void
testFoldSizes(void) {
    static const char strings[] = "(for $i in 1 to %d return "
                                  "'abcdefghijklmnopqrstuvwxyz012345')";
    char small[128];
    char large[128];
    char test[256];
    char *expr;
    xp3Expr *compiled;
    xp3AstNode *child;
    int constants = 0;
    int left = 0;

    /* Strings of 32 bytes, 1000 and 2100 of them */
    snprintf(small, sizeof(small), strings, 1000);
    snprintf(large, sizeof(large), strings, 2100);
    checkFoldSize(small, "", 0, "", XP3_AST_CONSTANT,
                  "a sequence of 32,000 bytes is folded");
    checkFoldSize(large, "", 0, "", XP3_AST_FOR,
                  "a sequence of 67,200 bytes is left");
    snprintf(test, sizeof(test), "%s[2100] = 'abcdefghijklmnopqrstuvwxyz"
             "012345'", large);
    compiled = xp3Compile(NULL, BAD_CAST test, NULL);
    check((compiled != NULL) &&
          (compiled->ast->root->kind == XP3_AST_BINARY) &&
          (xp3EvaluateBoolean(compiled, NULL, NULL) == 1),
          "a sequence that wasn't folded is evaluated");
    xp3FreeExpr(compiled);

    /* Decimal digits */
    checkFoldSize("", "9", 60000, " + 1", XP3_AST_CONSTANT,
                  "an integer of 60,000 digits is folded");
    checkFoldSize("", "9", 70000, " + 1", XP3_AST_BINARY,
                  "an integer of 70,000 digits is left");
    expr = repeatExpr("", "9", "", 70000, " + 1 > 1");
    compiled = (expr != NULL) ? xp3Compile(NULL, BAD_CAST expr, NULL) : NULL;
    check((compiled != NULL) &&
          (compiled->ast->root->kind == XP3_AST_BINARY) &&
          (xp3EvaluateBoolean(compiled, NULL, NULL) == 1),
          "an integer that wasn't folded is evaluated");
    xp3FreeExpr(compiled);
    xmlFree(expr);

    /* 40 sequences of 32,000 bytes: 32 fit in 1 MB */
    expr = repeatExpr("(", small, ", ", 40, ")");
    compiled = (expr != NULL) ? xp3Compile(NULL, BAD_CAST expr, NULL) : NULL;
    if ((compiled == NULL) ||
        (compiled->ast->root->kind != XP3_AST_SEQUENCE)) {
        check(0, "a sequence of 1,280,000 bytes is left");
    } else {
        for (child = compiled->ast->root->first; child != NULL;
             child = child->next) {
            if (child->kind == XP3_AST_CONSTANT)
                constants++;
            else if (child->kind == XP3_AST_FOR)
                left++;
        }
        check((constants == 32) && (left == 8),
              "32 sequences of 32,000 bytes of 40 are folded");
    }
    xp3FreeExpr(compiled);
    xmlFree(expr);
}

/*
 * A fold whose string would pass the byte limit stops at the limit,
 * before the string is built: here it would be 9 MB. Evaluating still
 * gives the string.
 */
static void
testFoldStringSize(void) {
    char *call = repeatExpr("string-join(1 to 9000, '", "a", "", 1000, "')");
    char *test = repeatExpr("string-join(1 to 9000, '", "a", "", 1000,
                            "') ne ''");
    xp3Expr *compiled = NULL;
    size_t largest;

    if ((call == NULL) || (test == NULL)) {
        check(0, "string fold expressions allocated");
        goto done;
    }
    if (!xp3TestAllocInstall()) {
        xp3TestSkip("this libxml2 ignores xmlMemSetup()");
        xp3TestAllocRestore();
        goto done;
    }
    compiled = xp3Compile(NULL, BAD_CAST call, NULL);
    largest = xp3TestAllocLargest();
    xp3TestAllocRestore();
    check((compiled != NULL) &&
          (compiled->ast->root->kind == XP3_AST_FUNCTION_CALL),
          "a string of 9 MB is left");
    check(largest < 1048576, "the fold stops at the byte limit");
    xp3FreeExpr(compiled);

    compiled = xp3Compile(NULL, BAD_CAST test, NULL);
    check((compiled != NULL) &&
          (compiled->ast->root->kind == XP3_AST_BINARY) &&
          (xp3EvaluateBoolean(compiled, NULL, NULL) == 1),
          "a string that wasn't folded is evaluated");
    xp3FreeExpr(compiled);

done:
    xmlFree(call);
    xmlFree(test);
}

/*
 * Extension functions
 */

#define EX_FN "Q{urn:example}"

/* Registration only; compiling never calls a nondeterministic function */
static xp3Sequence *
extTwice(xp3FunctionCall *call, xp3Sequence **args, int count,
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

/* An error, so a fold of it is dropped */
static xp3Sequence *
extFail(xp3FunctionCall *call, xp3Sequence **args, int count,
        void *userData) {
    (void) args;
    (void) count;
    (void) userData;
    xp3FunctionError(call, NULL, BAD_CAST "FORG0001", NULL);
    return(NULL);
}

/* The optimizing context, with ex:det, ex:nondet, ex:fail and ex:f#0
 * and #1 registered */
static xp3StaticContext *
extensionContext(xp3LanguageLevel level) {
    xp3StaticContext *ctx = xp3NewStaticContext();

    if ((ctx == NULL) ||
        (xp3SetStaticContextLanguageLevel(ctx, level) < 0) ||
        (xp3DeclareNamespace(ctx, BAD_CAST "ex",
                             BAD_CAST "urn:example") < 0) ||
        (xp3DeclareVariable(ctx, NULL, BAD_CAST "v") < 0) ||
        (xp3RegisterFunction(ctx, BAD_CAST "ex:det($a as xs:integer) as "
                             "xs:integer", XP3_FUNCTION_DETERMINISTIC,
                             extTwice, NULL, NULL) < 0) ||
        (xp3RegisterFunction(ctx, BAD_CAST "ex:nondet($a as xs:integer) as "
                             "xs:integer", 0, extTwice, NULL, NULL) < 0) ||
        (xp3RegisterFunction(ctx, BAD_CAST "ex:fail($a)",
                             XP3_FUNCTION_DETERMINISTIC, extFail, NULL,
                             NULL) < 0) ||
        (xp3RegisterFunction(ctx, BAD_CAST "ex:f()", 0, extTwice, NULL,
                             NULL) < 0) ||
        (xp3RegisterFunction(ctx, BAD_CAST "ex:f($a)", 0, extTwice, NULL,
                             NULL) < 0)) {
        xp3FreeStaticContext(ctx);
        return(NULL);
    }
    return(ctx);
}

static const struct {
    const char *expr;
    const char *tree;
} extensionCases[] = {
    /* A deterministic call with constant arguments folds like a
     * built-in one; a nondeterministic one never does */
    { "ex:det(1 + 1)", "(constant integer:4)" },
    { "ex:det(2) + 1", "(constant integer:5)" },
    { "ex:nondet(2)", "(call " EX_FN "nondet (constant integer:2))" },
    { "ex:det(ex:nondet(2))",
      "(call " EX_FN "det (call " EX_FN "nondet (constant integer:2)))" },
    { "ex:det($v)", "(call " EX_FN "det (var v))" },
    /* A fold that raises an error is dropped, as for built-ins */
    { "ex:fail(1)", "(call " EX_FN "fail (constant integer:1))" },
    /* Arities, arrows and references */
    { "ex:f(), ex:f(1)",
      "(sequence (call " EX_FN "f) (call " EX_FN "f (constant integer:1)))" },
    { "2 => ex:det()", "(constant integer:4)" },
    { "ex:f#1", "(function-ref " EX_FN "f#1)" }
};

static const struct {
    const char *expr;
    const char *message;
} extensionMessages[] = {
    { "ex:f(1, 2)", "function ex:f does not take 2 arguments" },
    { "ex:det#0", "function ex:det does not take 0 arguments" },
    { "ex:g()", "unknown function ex:g#0" },
    { "ex:f#99999999999999999999",
      "function ex:f does not take that many arguments" }
};

static void
testExtensionFunctions(void) {
    xp3StaticContext *ctx = extensionContext(XP3_XPATH_31);
    const xp3ExtFunction *registered;
    xp3Error *err = NULL;
    xp3Expr *compiled;
    size_t i;

    if (ctx == NULL) {
        check(0, "extension context created");
        return;
    }
    for (i = 0; i < sizeof(extensionCases) / sizeof(extensionCases[0]); i++) {
        xmlChar *tree = compileToString(ctx, extensionCases[i].expr, &err);

        if ((tree == NULL) ||
            !xmlStrEqual(tree, BAD_CAST extensionCases[i].tree)) {
            xp3TestFail("'%s': expected %s, got %s",
                        extensionCases[i].expr, extensionCases[i].tree,
                        (tree != NULL) ? (const char *) tree :
                        (const char *) xp3ErrorCode(err));
        }
        xmlFree(tree);
        xp3ErrorFree(err);
        err = NULL;
    }

    /* The expression holds a copy of the entry, once per function */
    registered = xp3StaticContextFunctions(ctx, BAD_CAST "urn:example",
                                           BAD_CAST "nondet");
    compiled = xp3Compile(ctx, BAD_CAST "ex:nondet(1), ex:nondet(2)", NULL);
    if ((compiled == NULL) || (registered == NULL)) {
        check(0, "extension calls compiled");
    } else {
        const xp3FuncInfo *first = compiled->ast->root->first->func;
        const xp3FuncInfo *second = compiled->ast->root->last->func;

        check((first != NULL) && (first != &registered->info) &&
              (first->flags & XP3_FUNC_EXTENSION) &&
              (((const xp3ExtFunction *) first)->impl == extTwice) &&
              (((const xp3ExtFunction *) first)->next == NULL),
              "a call refers to the expression's copy of the function");
        check(first == second, "each function is copied once");
    }
    xp3FreeExpr(compiled);

    /* fn:function-lookup can find any of them when it runs, so an
     * expression with it copies all, in its own entries (D73) */
    compiled = xp3Compile(ctx, BAD_CAST "function-lookup(xs:QName('ex:f'), "
                          "0), ex:nondet(1)", NULL);
    if (compiled == NULL) {
        check(0, "function-lookup compiled");
    } else {
        const xp3FuncInfo *call = compiled->ast->root->last->func;
        int found = 0;
        int j;

        check(compiled->extensionCount == 5, "all five functions copied");
        for (j = 0; j < compiled->extensionCount; j++) {
            const xp3ExtFunction *copy = compiled->extensions[j];

            check((copy->next == NULL) &&
                  (copy->info.flags & XP3_FUNC_EXTENSION),
                  "a copy of one function");
            if (&copy->info == call)
                found = 1;
        }
        check(found, "a static call shares the copy");
    }
    xp3FreeExpr(compiled);
    compiled = xp3Compile(ctx, BAD_CAST "function-lookup#2", NULL);
    check((compiled != NULL) && (compiled->extensionCount == 5),
          "a reference to function-lookup copies them too");
    xp3FreeExpr(compiled);
    compiled = xp3Compile(ctx, BAD_CAST "ex:f#1, ex:f(?)", NULL);
    check((compiled != NULL) && (compiled->extensionCount == 0) &&
          (compiled->extensions == NULL),
          "references to named functions copy only those");
    xp3FreeExpr(compiled);

    /* XPST0017 knows the arities of extension names */
    for (i = 0; i < sizeof(extensionMessages) / sizeof(extensionMessages[0]);
         i++) {
        compiled = xp3Compile(ctx, BAD_CAST extensionMessages[i].expr, &err);
        check((compiled == NULL) &&
              xmlStrEqual(xp3ErrorCode(err), BAD_CAST "XPST0017") &&
              xmlStrEqual(xp3ErrorMessage(err),
                          BAD_CAST extensionMessages[i].message),
              extensionMessages[i].message);
        xp3ErrorFree(err);
        err = NULL;
    }
    xp3FreeStaticContext(ctx);

    /* Extension functions exist at every level */
    ctx = extensionContext(XP3_XPATH_20);
    compiled = xp3Compile(ctx, BAD_CAST "ex:nondet(1), ex:f()", NULL);
    check(compiled != NULL, "extension functions exist in XPath 2.0");
    xp3FreeExpr(compiled);
    xp3FreeStaticContext(ctx);
}

/* Compiling calls of extension functions, with each allocation failing
 * in turn: copying the entries, and folding */
static void
checkExtensionAllocationFailures(const char *text, const char *expected) {
    xp3StaticContext *ctx = extensionContext(XP3_XPATH_31);
    int i;

    if (ctx == NULL) {
        check(0, "extension context created");
        return;
    }
    if (!xp3TestAllocInstall()) {
        xp3TestSkip("this libxml2 ignores xmlMemSetup()");
        xp3TestAllocRestore();
        xp3FreeStaticContext(ctx);
        return;
    }
    for (i = 0; i < 1000; i++) {
        xp3Error *err = NULL;
        xp3Expr *compiled;
        xmlChar *tree;

        xp3TestAllocFailAt(i);
        compiled = xp3Compile(ctx, BAD_CAST text, &err);
        if (!xp3TestAllocFailed()) {
            xp3TestAllocFailAt(-1);
            tree = (compiled != NULL) ?
                   xp3AstToString(compiled->ast->root) : NULL;
            check((tree != NULL) && xmlStrEqual(tree, BAD_CAST expected),
                  "extension calls compiled after allocation failures");
            xmlFree(tree);
            xp3FreeExpr(compiled);
            break;
        }
        xp3TestAllocFailAt(-1);
        check((compiled == NULL) && (err != NULL) &&
              (strcmp((const char *) xp3ErrorCode(err), "NO_MEMORY") == 0),
              "a failed allocation compiling extension calls is NO_MEMORY");
        xp3ErrorFree(err);
        xp3FreeExpr(compiled);
    }
    check((i > 0) && (i < 1000), "extension compile failure points");
    xp3TestAllocRestore();
    xp3FreeStaticContext(ctx);
}

static void
testExtensionAllocationFailures(void) {
    checkExtensionAllocationFailures("ex:nondet($v), ex:det(3), ex:f(), "
                                     "ex:nondet(1)",
                                     "(sequence (call " EX_FN "nondet "
                                     "(var v)) (constant integer:6) "
                                     "(call " EX_FN "f) (call " EX_FN
                                     "nondet (constant integer:1)))");
    /* Copying all of them for fn:function-lookup */
    checkExtensionAllocationFailures("ex:f#0, function-lookup#2",
                                     "(sequence (function-ref " EX_FN
                                     "f#0) (function-ref " FN
                                     "function-lookup#2))");
}

int
main(void) {
    xmlInitParser();

    XP3_TEST_RUN(testTrees);
    XP3_TEST_RUN(testConstructorTypes);
    XP3_TEST_RUN(testErrors);
    XP3_TEST_RUN(testMessages);
    XP3_TEST_RUN(testSlots);
    XP3_TEST_RUN(testDeclaredVariables);
    XP3_TEST_RUN(testApi);
    XP3_TEST_RUN(testOptimize);
    XP3_TEST_RUN(testFoldBudget);
    XP3_TEST_RUN(testFoldSizes);
    XP3_TEST_RUN(testFoldStringSize);
    XP3_TEST_RUN(testAllocationFailures);
    XP3_TEST_RUN(testExtensionFunctions);
    XP3_TEST_RUN(testExtensionAllocationFailures);

    return(xp3TestDone());
}
