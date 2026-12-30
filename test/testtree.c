/*
 * testtree.c: tests for the lifetime and identity of the trees the
 * library builds
 *
 * fn:analyze-string, fn:json-to-xml, fn:parse-xml and
 * fn:parse-xml-fragment build trees of their own (doc/DESIGN.md 4.6).
 * A tree lives while the evaluation that built it runs, and after it
 * while a value holds one of its nodes: results outlive the compiled
 * expression and the dynamic context, and sequences the application
 * makes from their nodes keep the tree too. ASan with leak checking
 * shows that each tree is freed once, with its last value. Allocation
 * failures while trees are built are tested in testnodefn.c.
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <libxml/parser.h>
#include <libxml/tree.h>
#include <libxml/xmlmemory.h>
#include <libxml/xmlstring.h>

#include <libxpath3/xpath3.h>
#include "private/xp3context.h"
#include "private/xp3tree.h"
#include "testtap.h"

#define BASE "http://example.com/dir/index.xml"

static void
check(int cond, const char *what) {
    xp3TestCheck(cond, what);
}

/* A static context with the static base URI BASE, optimizing or not */
static xp3StaticContext *
newContext(int optimize) {
    xp3StaticContext *sctx = xp3NewStaticContext();

    if ((sctx == NULL) || (xp3SetBaseURI(sctx, BAD_CAST BASE) < 0)) {
        xp3FreeStaticContext(sctx);
        return(NULL);
    }
    sctx->noOptimize = !optimize;
    return(sctx);
}

/*
 * Compile and evaluate an expression with a context node, or none,
 * and free the compiled expression, the dynamic context and the static
 * context before returning the result. Returns NULL on any error.
 */
static xp3Sequence *
evaluateAlone(const char *expr, xmlNodePtr contextNode, int optimize) {
    xp3StaticContext *sctx = newContext(optimize);
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3Expr *compiled = NULL;
    xp3Error *err = NULL;
    xp3Sequence *result = NULL;

    if ((sctx != NULL) && (ctx != NULL))
        compiled = xp3Compile(sctx, BAD_CAST expr, &err);
    if ((compiled != NULL) && (contextNode != NULL) &&
        (xp3SetContextNode(ctx, contextNode) < 0)) {
        xp3FreeExpr(compiled);
        compiled = NULL;
    }
    if (compiled != NULL)
        result = xp3Evaluate(compiled, ctx, &err);
    if ((result == NULL) && (err != NULL))
        xp3TestFail("%s: %s %s", expr, (const char *) xp3ErrorCode(err),
                    (const char *) xp3ErrorMessage(err));
    xp3ErrorFree(err);
    xp3FreeExpr(compiled);
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(sctx);
    return(result);
}

/* The string value of the item at index, compared with expected */
static int
stringIs(const xp3Sequence *seq, size_t index, const char *expected) {
    xmlChar *str = xp3SequenceStringValue(seq, index);
    int ret = (str != NULL) && xmlStrEqual(str, BAD_CAST expected);

    xmlFree(str);
    return(ret);
}

/* Results outlive the expression and the contexts, and their nodes
 * read correctly */
static void
testResultOutlivesEvaluation(void) {
    static const struct {
        const char *expr;
        const char *name;
        const char *value;
    } cases[] = {
        { "analyze-string('abc', 'b')", "analyze-string-result", "abc" },
        { "analyze-string('abc', '(b)')//fn:group", "group", "b" },
        { "json-to-xml('{\"a\": [1, \"x\"]}')/*/*", "array", "1x" },
        { "parse-xml('<a><b>t</b></a>')/a/b", "b", "t" },
        { "parse-xml-fragment('x<c>y</c>')/c", "c", "y" },
        { "parse-xml('<a k=\"v\"/>')/a/@k", "k", "v" }
    };
    size_t i;
    int optimize;

    for (optimize = 1; optimize >= 0; optimize--) {
        for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
            xp3Sequence *result = evaluateAlone(cases[i].expr, NULL,
                                                optimize);
            xmlNodePtr node = xp3SequenceNode(result, 0);

            if ((node == NULL) ||
                !xmlStrEqual(node->name, BAD_CAST cases[i].name) ||
                !stringIs(result, 0, cases[i].value) ||
                (xp3TreeOf(node) == NULL))
                xp3TestFail("%s: the node after the evaluation",
                            cases[i].expr);
            xp3FreeSequence(result);
        }
    }
}

/* A sequence made from the nodes of a result keeps their tree after
 * the result is freed */
static void
testNodeSequenceKeepsTree(void) {
    xp3Sequence *result = evaluateAlone("parse-xml('<a><b>1</b><b>2</b>"
                                        "</a>')//b", NULL, 1);
    xp3Sequence *nodes = NULL;
    xp3Sequence *again = NULL;
    xmlNodePtr list[2];

    list[0] = xp3SequenceNode(result, 1);
    list[1] = xp3SequenceNode(result, 0);
    if ((list[0] == NULL) || (list[1] == NULL)) {
        check(0, "the result has two nodes");
        xp3FreeSequence(result);
        return;
    }
    nodes = xp3NewNodeSequence(list, 2);
    xp3FreeSequence(result);
    check((nodes != NULL) && stringIs(nodes, 0, "2") &&
          stringIs(nodes, 1, "1"), "the nodes read after the result");

    /* The tree also serves as the context of another evaluation */
    if (nodes != NULL)
        again = evaluateAlone("string(../b[1])", xp3SequenceNode(nodes, 0),
                              1);
    check((again != NULL) && stringIs(again, 0, "1"),
          "the nodes serve as a context node");
    xp3FreeSequence(again);
    xp3FreeSequence(nodes);
}

/* A reference held by xp3SequenceRef() keeps the tree too */
static void
testSequenceRef(void) {
    xp3Sequence *result = evaluateAlone("json-to-xml('[\"x\"]')", NULL, 1);
    xp3Sequence *ref = xp3SequenceRef(result);

    xp3FreeSequence(result);
    check((ref != NULL) && stringIs(ref, 0, "x"),
          "the second reference keeps the tree");
    xp3FreeSequence(ref);
}

/* Identity and order within one evaluation, optimized or not */
static void
testIdentity(void) {
    static const struct {
        const char *expr;
        const char *expected;
    } cases[] = {
        /* An id of a tree whose items are all gone before the next is
         * built still differs: the evaluation holds the first */
        { "generate-id(parse-xml('<a/>')) ne generate-id(parse-xml('<a/>'))",
          "true" },
        { "count(distinct-values((1 to 20) ! "
          "generate-id(analyze-string('a', 'a'))))", "20" },
        { "let $t := parse-xml('<a/>') return $t is $t", "true" },
        { "parse-xml('<a/>') is parse-xml('<a/>')", "false" },
        { "let $t := json-to-xml('[1]') return "
          "(($t, json-to-xml('[1]'), $t) / .) => count()", "2" },
        /* Order between a created tree and the context document is the
         * same every time it is asked in one evaluation */
        { "let $t := parse-xml('<b/>')/b, $c := /r return "
          "(($t << $c) = ($t << $c)) and (($t << $c) ne ($c << $t))",
          "true" },
        { "let $t := parse-xml('<b/>')/b return count(($t, /r, $t, /r))",
          "4" },
        { "count((parse-xml('<b/>')/b, /r) | /r)", "2" },
        { "let $t := analyze-string('ab', '(a)') return "
          "$t//fn:group[1] << $t//fn:non-match[1]", "true" }
    };
    xmlDocPtr doc = xmlReadMemory("<r><x/></r>", 11, "doc.xml", NULL, 0);
    size_t i;
    int optimize;

    if (doc == NULL) {
        check(0, "document parsed");
        return;
    }
    for (optimize = 1; optimize >= 0; optimize--) {
        for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
            xp3Sequence *result = evaluateAlone(cases[i].expr,
                                                (xmlNodePtr) doc, optimize);

            if ((result == NULL) || !stringIs(result, 0, cases[i].expected))
                xp3TestFail("%s, optimize %d", cases[i].expr, optimize);
            xp3FreeSequence(result);
        }
    }
    xmlFreeDoc(doc);
}

/* An evaluation that fails frees the trees it built, also when the
 * error comes after them; ASan shows leaks */
static void
testFailedEvaluation(void) {
    static const char *const cases[] = {
        "(parse-xml('<a/>'), analyze-string('a', 'a'), "
        "json-to-xml('[1]'), error())",
        "parse-xml('<a/>')/a ! error(QName('', 'E'), 'x', .)",
        "for $i in 1 to 3 return (parse-xml-fragment('x'), "
        "json-to-xml('[1,'))"
    };
    xp3StaticContext *sctx = newContext(1);
    size_t i;

    if (sctx == NULL) {
        check(0, "static context created");
        return;
    }
    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        xp3DynamicContext *ctx = xp3NewDynamicContext();
        xp3Error *err = NULL;
        xp3Expr *compiled = xp3Compile(sctx, BAD_CAST cases[i], &err);
        xp3Sequence *result = NULL;

        if ((compiled != NULL) && (ctx != NULL))
            result = xp3Evaluate(compiled, ctx, &err);
        check((result == NULL) && (err != NULL),
              "the evaluation fails");
        xp3FreeSequence(result);
        xp3ErrorFree(err);
        xp3FreeExpr(compiled);
        xp3FreeDynamicContext(ctx);
    }
    xp3FreeStaticContext(sctx);
}

/* Function items that return created nodes, called after the
 * expression is freed: each call has its own evaluation */
static void
testFunctionItems(void) {
    xp3Sequence *func = evaluateAlone("function($s) { parse-xml($s)/* }",
                                      NULL, 1);
    xp3Sequence *arg = NULL;
    xp3Sequence *first = NULL;
    xp3Sequence *second = NULL;
    xp3Error *err = NULL;
    const xmlChar *strs[1];

    strs[0] = BAD_CAST "<a>1</a>";
    arg = xp3NewStringSequence(strs, 1);
    if ((func == NULL) || (arg == NULL)) {
        check(0, "function item made");
        goto done;
    }
    first = xp3CallFunction(func, 0, NULL, &arg, 1, &err);
    if (first != NULL)
        second = xp3CallFunction(func, 0, NULL, &arg, 1, &err);
    xp3FreeSequence(func);
    func = NULL;
    check((first != NULL) && (second != NULL) && stringIs(first, 0, "1") &&
          (xp3SequenceNode(first, 0) != xp3SequenceNode(second, 0)),
          "each call builds a tree that outlives it");

done:
    xp3ErrorFree(err);
    xp3FreeSequence(first);
    xp3FreeSequence(second);
    xp3FreeSequence(arg);
    xp3FreeSequence(func);
}

/* The holder: the marker, the reference count, a fragment root */
static void
testHolder(void) {
    xp3Tree *tree = xp3TreeNew(NULL);
    xmlNodePtr root;
    xmlDocPtr plain = xmlNewDoc(BAD_CAST "1.0");

    if ((tree == NULL) || (plain == NULL)) {
        check(0, "trees created");
        xp3TreeUnref(tree);
        xmlFreeDoc(plain);
        return;
    }
    root = xp3TreeAddElement(tree->doc, NULL, NULL, "r");
    tree->fragment = root;
    check((root != NULL) && (xp3TreeOf(root) == tree) &&
          (xp3TreeOf((xmlNodePtr) tree->doc) == tree),
          "nodes of a built tree are found");
    check(xp3TreeAddText(tree->doc, root, BAD_CAST "", 0) == 0,
          "empty text adds nothing");
    check((root != NULL) && (root->children == NULL), "no empty text node");

    /* _private of another document is the application's */
    plain->_private = tree;
    check(xp3TreeOf((xmlNodePtr) plain) == NULL,
          "other documents are not the library's");
    plain->_private = NULL;
    xmlFreeDoc(plain);

    xp3TreeRef(tree);
    xp3TreeUnref(tree);
    check(xp3TreeOf((xmlNodePtr) tree->doc) == tree,
          "the tree lives while a reference is left");
    xp3TreeUnref(tree);
    xp3TreeUnref(NULL);
}

int
main(void) {
    xmlInitParser();
    XP3_TEST_RUN(testResultOutlivesEvaluation);
    XP3_TEST_RUN(testNodeSequenceKeepsTree);
    XP3_TEST_RUN(testSequenceRef);
    XP3_TEST_RUN(testIdentity);
    XP3_TEST_RUN(testFailedEvaluation);
    XP3_TEST_RUN(testFunctionItems);
    XP3_TEST_RUN(testHolder);
    return(xp3TestDone());
}
