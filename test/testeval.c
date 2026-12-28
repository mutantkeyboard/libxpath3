/*
 * testeval.c: tests for the dynamic context and evaluation
 *
 * Each case evaluates an expression and compares a description of the
 * result: "e:name#id" for elements (with their id attribute), "a:name"
 * for attributes, "t:text", "c:text", "p:target" and "d" for the other
 * nodes, "type:value" for atomic values, "map:size" for maps, and
 * "error:CODE" for errors.
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <locale.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <libxml/parser.h>
#include <libxml/tree.h>
#include <libxml/xmlmemory.h>
#include <libxml/xmlversion.h>

#include <libxpath3/xpath3.h>
#include "private/xp3array.h"
#include "private/xp3context.h"
#include "private/xp3decimal.h"
#include "private/xp3double.h"
#include "private/xp3eval.h"
#include "private/xp3funcitem.h"
#include "private/xp3map.h"
#include "private/xp3nodes.h"
#include "private/xp3ops.h"
#include "private/xp3regex.h"
#include "private/xp3static.h"
#include "private/xp3types.h"
#include "private/xp3value.h"
#include "testalloc.h"
#include "testtap.h"

static void
check(int cond, const char *what) {
    xp3TestCheck(cond, what);
}

static const char xp3TestDoc[] =
    "<r a='1'>"
    "<x id='x1'>one</x>"
    "<x id='x2'>two<y/></x>"
    "<!--c--><?pi d?>tail"
    "<z><x id='x3'/></z>"
    "</r>";

/*
 * Describing results
 */

static size_t
appendText(char *out, size_t size, size_t used, const char *text) {
    if (used < size)
        snprintf(out + used, size - used, "%s%s", (used > 0) ? " " : "",
                 text);
    return(used + strlen(text) + ((used > 0) ? 1 : 0));
}

/* A function item: "function:fn:upper-case#1", or "function:#2"
 * without a name */
static void
describeFunction(const xp3FuncItem *func, char *out, size_t size) {
    const xmlChar *localName;
    const xmlChar *prefix;

    if (!xp3FuncItemName(func, NULL, &localName, &prefix))
        snprintf(out, size, "function:#%d", func->arity);
    else
        snprintf(out, size, "function:%s:%s#%d", (const char *) prefix,
                 (const char *) localName, func->arity);
}

static void
describe(const xp3Sequence *seq, char *out, size_t size);

/* Append text at out + used, cut where the buffer of size bytes is
 * full and always terminated, as snprintf() would; returns used plus
 * the length of text, so that the caller can tell it was cut */
static size_t
appendRaw(char *out, size_t size, size_t used, const char *text) {
    size_t len = strlen(text);

    if (used < size) {
        size_t room = size - used - 1;
        size_t copied = (len < room) ? len : room;

        memcpy(out + used, text, copied);
        out[used + copied] = 0;
    }
    return(used + len);
}

/* An array: "[member, ...]", with a member that is not one item in
 * parentheses, so [1, (2, 3), [], ()] is "[integer:1, (integer:2
 * integer:3), [], ()]" */
static void
describeArray(const xp3Array *array, char *out, size_t size) {
    size_t used = 0;
    size_t i;

    used = appendRaw(out, size, used, "[");
    for (i = 0; i < array->size; i++) {
        const xp3Value *member = array->members[i];
        int paren = (xp3ValueCount(member) != 1);
        char text[512];

        describe(member, text, sizeof(text));
        if (i > 0)
            used = appendRaw(out, size, used, ", ");
        if (paren)
            used = appendRaw(out, size, used, "(");
        used = appendRaw(out, size, used, text);
        if (paren)
            used = appendRaw(out, size, used, ")");
    }
    appendRaw(out, size, used, "]");
}

static void
describeItem(const xp3Sequence *seq, size_t index, char *out, size_t size) {
    xmlNodePtr node = xp3SequenceNode(seq, index);
    xmlChar *value = xp3SequenceStringValue(seq, index);
    xmlChar *id;
    xp3Item item;

    out[0] = 0;
    if (node == NULL) {
        int found = xp3ValueItemAt(seq, index, &item);

        if ((found > 0) && (item.kind == XP3_ITEM_ATOMIC))
            snprintf(out, size, "%s:%s",
                     (const char *) xp3TypeLocalName(item.u.atomic->type),
                     (value != NULL) ? (const char *) value : "?");
        else if ((found > 0) && (item.kind == XP3_ITEM_FUNCTION))
            describeFunction(item.u.function, out, size);
        else if ((found > 0) && (item.kind == XP3_ITEM_MAP))
            snprintf(out, size, "map:%lu", (unsigned long) item.u.map->size);
        else if ((found > 0) && (item.kind == XP3_ITEM_ARRAY))
            describeArray(item.u.array, out, size);
        else
            snprintf(out, size, "?");
        if (found > 0)
            xp3ItemUnref(item);
        xmlFree(value);
        return;
    }
    switch (xp3NodeGetKind(node)) {
        case XP3_NODE_DOCUMENT:
            snprintf(out, size, "d");
            break;
        case XP3_NODE_ELEMENT:
            id = xmlGetProp(node, BAD_CAST "id");
            snprintf(out, size, "e:%s%s%s", (const char *) node->name,
                     (id != NULL) ? "#" : "",
                     (id != NULL) ? (const char *) id : "");
            xmlFree(id);
            break;
        case XP3_NODE_ATTRIBUTE:
            snprintf(out, size, "a:%s", (const char *) node->name);
            break;
        case XP3_NODE_TEXT:
            snprintf(out, size, "t:%s", (const char *) value);
            break;
        case XP3_NODE_COMMENT:
            snprintf(out, size, "c:%s", (const char *) value);
            break;
        case XP3_NODE_PI:
            snprintf(out, size, "p:%s", (const char *) node->name);
            break;
        default:
            snprintf(out, size, "none");
            break;
    }
    xmlFree(value);
}

static void
describe(const xp3Sequence *seq, char *out, size_t size) {
    size_t used = 0;
    size_t i;

    out[0] = 0;
    for (i = 0; i < xp3SequenceLength(seq); i++) {
        char item[512];

        describeItem(seq, i, item, sizeof(item));
        used = appendText(out, size, used, item);
    }
}

/* Compile and evaluate, and describe the result or the error */
static void
run(const xp3StaticContext *sctx, xp3DynamicContext *ctx, const char *expr,
    char *out, size_t size) {
    xp3Error *err = NULL;
    xp3Expr *compiled = xp3Compile(sctx, BAD_CAST expr, &err);
    xp3Sequence *result = NULL;

    if (compiled != NULL)
        result = xp3Evaluate(compiled, ctx, &err);
    if (result != NULL)
        describe(result, out, size);
    else
        snprintf(out, size, "error:%s",
                 (const char *) xp3ErrorCode(err));
    xp3FreeSequence(result);
    xp3FreeExpr(compiled);
    xp3ErrorFree(err);
}

static void
checkEval(const xp3StaticContext *sctx, xp3DynamicContext *ctx,
          const char *expr, const char *expected) {
    char actual[1024];

    run(sctx, ctx, expr, actual, sizeof(actual));
    if (strcmp(actual, expected) != 0) {
        xp3TestFail("%s\n  expected: %s\n  actual:   %s",
                    expr, expected, actual);
    }
}

/*
 * Cases
 */

typedef struct {
    const char *expr;
    const char *expected;
} xp3EvalCase;

/* Collation URIs as XPath string literals; UCA is open for a query */
#define HTML_ASCII "'http://www.w3.org/2005/xpath-functions/collation/" \
                   "html-ascii-case-insensitive'"
#define UCA "'http://www.w3.org/2013/collation/UCA"

/* Evaluated with the element r as the context node */
static const xp3EvalCase xp3Cases[] = {
    /* Literals and sequences */
    { "1", "integer:1" },
    { "1.50", "decimal:1.5" },
    { "1e2", "double:100" },
    { "'a''b'", "string:a'b" },
    { "()", "" },
    { "(1, 'a', (), (2, 3))", "integer:1 string:a integer:2 integer:3" },
    { "123456789012345678901234567890",
      "integer:123456789012345678901234567890" },
    { ".", "e:r" },

    /* Steps and node tests */
    { "x", "e:x#x1 e:x#x2" },
    { "child::x", "e:x#x1 e:x#x2" },
    { "*", "e:x#x1 e:x#x2 e:z" },
    { "node()", "e:x#x1 e:x#x2 c:c p:pi t:tail e:z" },
    { "text()", "t:tail" },
    { "comment()", "c:c" },
    { "processing-instruction()", "p:pi" },
    { "processing-instruction(pi)", "p:pi" },
    { "processing-instruction('pi')", "p:pi" },
    { "processing-instruction(other)", "" },
    { "@*", "a:a" },
    { "@a", "a:a" },
    { "@b", "" },
    { "attribute::attribute(a)", "a:a" },
    { "@attribute(*, xs:untypedAtomic)", "a:a" },
    { "@attribute(*, xs:anyAtomicType)", "a:a" },
    { "@attribute(*, xs:integer)", "" },
    { "element()", "e:x#x1 e:x#x2 e:z" },
    { "element(x)", "e:x#x1 e:x#x2" },
    { "element(*, xs:untyped)", "e:x#x1 e:x#x2 e:z" },
    { "element(x, xs:anyType)", "e:x#x1 e:x#x2" },
    { "element(*, xs:string)", "" },
    { "*:x", "e:x#x1 e:x#x2" },
    { "Q{}*", "e:x#x1 e:x#x2 e:z" },
    { "Q{urn:other}*", "" },
    { "child::namespace-node()", "" },
    { "self::document-node()", "" },
    { "self::document-node(element(r))", "" },
    { "Q{}x", "e:x#x1 e:x#x2" },
    { "Q{urn:other}x", "" },
    { "self::r", "e:r" },
    { "self::x", "" },
    { "parent::node()", "d" },
    { "..", "d" },
    { "../..", "" },
    { "x/@id", "a:id a:id" },
    { "x/text()", "t:one t:two" },
    { "x[2]/y/ancestor::*", "e:r e:x#x2" },
    { "x[2]/y/ancestor::*[1]", "e:x#x2" },
    { "x[2]/y/ancestor-or-self::node()", "d e:r e:x#x2 e:y" },
    { "z/x/preceding::x", "e:x#x1 e:x#x2" },
    { "z/x/preceding::x[1]", "e:x#x2" },
    { "x[1]/following-sibling::*", "e:x#x2 e:z" },
    { "z/preceding-sibling::node()[2]", "p:pi" },
    { "x[1]/following::x", "e:x#x2 e:x#x3" },
    { "descendant::x", "e:x#x1 e:x#x2 e:x#x3" },
    { "descendant-or-self::*[@id = 'x3']", "e:x#x3" },

    /* Paths */
    { "/", "d" },
    { "/r", "e:r" },
    { "/self::document-node()", "d" },
    { "/self::document-node(element(r))", "d" },
    { "/self::document-node(element(q))", "" },
    { "//x", "e:x#x1 e:x#x2 e:x#x3" },
    { "//x/@id", "a:id a:id a:id" },
    { "//@id/..", "e:x#x1 e:x#x2 e:x#x3" },
    { "//x[1]", "e:x#x1 e:x#x3" },
    { "(//x)[1]", "e:x#x1" },
    { "(//x)[3]", "e:x#x3" },
    { "//y/../..", "e:r" },
    { "x/..", "e:r" },
    { "(x[2], x[1])/.", "e:x#x1 e:x#x2" },
    { "(x, x)", "e:x#x1 e:x#x2 e:x#x1 e:x#x2" },
    { "(x, x)/.", "e:x#x1 e:x#x2" },
    { "x/(*, @id)", "a:id a:id e:y" },
    { "x/1", "integer:1 integer:1" },
    { "x/'a'", "string:a string:a" },
    { "x/(., 1)", "error:XPTY0018" },
    { "(1, 2)/x", "error:XPTY0019" },
    { "1/x", "error:XPTY0019" },
    { "x/1/x", "error:XPTY0019" },
    { "(1, 2)[x]", "error:XPTY0020" },
    { "(1)[/]", "error:XPTY0020" },

    /* Predicates */
    { "x[2]", "e:x#x2" },
    { "x[3]", "" },
    { "x[0]", "" },
    { "x[1.0]", "e:x#x1" },
    { "x[1.5]", "" },
    { "x[2e0]", "e:x#x2" },
    { "x[y]", "e:x#x2" },
    { "x[@id][2]", "e:x#x2" },
    { "x[2][1]", "e:x#x2" },
    { "x[1][2]", "" },
    { "(1, 2, 3)[2]", "integer:2" },
    { "('a', 'b')['x']", "string:a string:b" },
    { "('a', 'b')['']", "" },
    { "(1, 2)[(1, 2)]", "error:FORG0006" },
    { "x[(1, 2)]", "error:FORG0006" },
    { "x[(y, 1)]", "e:x#x1 e:x#x2" },

    /* for, let, some, every, if, and, or */
    { "for $i in (1, 2) return ($i, 'x')",
      "integer:1 string:x integer:2 string:x" },
    { "for $a in x, $b in $a/@id return $b", "a:id a:id" },
    { "for $a in x return $a/y", "e:y" },
    { "for $a in () return 1", "" },
    { "let $a := x return $a[2]", "e:x#x2" },
    { "let $a := 1, $b := ($a, 2) return $b", "integer:1 integer:2" },
    { "let $a := 1 return let $a := 2 return $a", "integer:2" },
    { "for $a in 1 return ((for $a in 2 return $a), $a)",
      "integer:2 integer:1" },
    { "let $a := 1, $b := (let $a := 2 return $a) return ($a, $b)",
      "integer:1 integer:2" },
    { "for $a in 1, $a in ($a + 1) return $a", "integer:2" },
    { "some $a in 1 satisfies ((every $a in 0 satisfies $a), $a)[2]",
      "boolean:true" },
    { "some $i in (0, 1) satisfies $i", "boolean:true" },
    { "some $i in (0, '') satisfies $i", "boolean:false" },
    { "every $i in (1, 'a') satisfies $i", "boolean:true" },
    { "every $i in (1, 0) satisfies $i", "boolean:false" },
    { "every $i in () satisfies $i", "boolean:true" },
    { "some $i in () satisfies $i", "boolean:false" },
    { "some $a in x, $b in $a/* satisfies $b", "boolean:true" },
    { "some $i in (1, 2) satisfies ($i, $i)", "error:FORG0006" },
    { "if (x) then 1 else 2", "integer:1" },
    { "if (q) then 1 else 2", "integer:2" },
    { "if ('') then 1 else 2", "integer:2" },
    { "if (0.0) then 1 else 2", "integer:2" },
    { "if (1e0) then 1 else 2", "integer:1" },
    { "if (x/@id) then 1 else 2", "integer:1" },
    { "if ((1, 2)) then 1 else 2", "error:FORG0006" },
    { "if (some $i in 1 satisfies $i) then 1 else 2", "integer:1" },
    { "if (every $i in 1 satisfies 0) then 1 else 2", "integer:2" },
    { "(1, 2) and x", "error:FORG0006" },
    { "(x and q) or (x and x)", "boolean:true" },
    { "x and q", "boolean:false" },
    { "x or q", "boolean:true" },
    { "'' or 0", "boolean:false" },
    { "x and 'a'", "boolean:true" },
    { "q and (1, 2)", "boolean:false" },
    { "x or (1, 2)", "boolean:true" },
    { "q or (1, 2)", "error:FORG0006" },

    /* Arithmetic */
    { "1 + 2", "integer:3" },
    { "5 - 7", "integer:-2" },
    { "2 * 3.5", "decimal:7" },
    { "7 div 2", "decimal:3.5" },
    { "6 div 2", "decimal:3" },
    { "7 idiv 2", "integer:3" },
    { "-7 idiv 2", "integer:-3" },
    { "7 mod -2", "integer:1" },
    { "-7 mod 2", "integer:-1" },
    { "1.5 + 1", "decimal:2.5" },
    { "0.1 + 0.2", "decimal:0.3" },
    { "0.1e0 + 0.2e0", "double:0.30000000000000004" },
    { "1e0 + 1", "double:2" },
    { "1e0 - 2", "double:-1" },
    { "2e0 * 3", "double:6" },
    { "xs:float(1.5) + 1", "float:2.5" },
    { "xs:float(1) + 1e0", "double:2" },
    { "99999999999999999999 * 99999999999999999999",
      "integer:9999999999999999999800000000000000000001" },
    { "1 div 0", "error:FOAR0001" },
    { "1 idiv 0", "error:FOAR0001" },
    { "1.0 mod 0", "error:FOAR0001" },
    { "1e0 div 0", "double:INF" },
    { "-1e0 div 0", "double:-INF" },
    { "0e0 div 0", "double:NaN" },
    { "1e0 idiv 0", "error:FOAR0001" },
    { "xs:double('INF') idiv 1", "error:FOAR0002" },
    { "xs:double('NaN') idiv 1", "error:FOAR0002" },
    { "7.5e0 idiv 2", "integer:3" },
    { "-7.5e0 idiv 2", "integer:-3" },
    { "1e300 idiv 1e-10", "error:FOCA0002" },
    { "xs:float(3e38) idiv xs:float(0.1)", "error:FOCA0002" },
    { "5.5e0 mod 2", "double:1.5" },
    { "-5.5e0 mod 2", "double:-1.5" },
    { "xs:float(5.5) idiv 2", "integer:2" },
    { "() + 1", "" },
    { "1 + ()", "" },
    { "(1, 2) + 1", "error:XPTY0004" },
    { "1 + (1, 2)", "error:XPTY0004" },
    { "'a' + 1", "error:XPTY0004" },
    { "xs:boolean('1') + 1", "error:XPTY0004" },
    { "@a + 1", "double:2" },
    { "x[1] + 1", "error:FORG0001" },
    { "1 + x[1]", "error:FORG0001" },
    { "for $a in x return $a + 1", "error:FORG0001" },
    { "-1", "integer:-1" },
    { "-(1.5)", "decimal:-1.5" },
    { "-xs:byte(1)", "integer:-1" },
    { "-xs:float(1)", "float:-1" },
    { "-1e0", "double:-1" },
    { "+xs:byte(1)", "integer:1" },
    { "+xs:unsignedLong(18446744073709551615)",
      "integer:18446744073709551615" },
    { "+1", "integer:1" },
    { "+(1.5)", "decimal:1.5" },
    { "+xs:float(1)", "float:1" },
    { "--1", "integer:1" },
    { "-()", "" },
    { "-@a", "double:-1" },
    { "-x[1]", "error:FORG0001" },
    { "+'a'", "error:XPTY0004" },
    { "-(1, 2)", "error:XPTY0004" },

    /* Value comparisons */
    { "1 eq 1", "boolean:true" },
    { "1 eq 1.0", "boolean:true" },
    { "1 eq 1e0", "boolean:true" },
    { "1 lt 2", "boolean:true" },
    { "2 le 1", "boolean:false" },
    { "2 gt 1.5", "boolean:true" },
    { "2 ge 2e0", "boolean:true" },
    { "1 ne 1", "boolean:false" },
    { "'a' lt 'b'", "boolean:true" },
    { "'b' eq 'b'", "boolean:true" },
    { "'a' eq 1", "error:XPTY0004" },
    { "@a eq '1'", "boolean:true" },
    { "@a eq 1", "error:XPTY0004" },
    { "() eq 1", "" },
    { "1 eq ()", "" },
    { "(1, 2) eq 1", "error:XPTY0004" },
    { "xs:double('NaN') eq xs:double('NaN')", "boolean:false" },
    { "xs:double('NaN') ne xs:double('NaN')", "boolean:true" },
    { "xs:double('NaN') lt 1", "boolean:false" },
    { "xs:double('NaN') ge 1", "boolean:false" },
    { "xs:float(0.1) eq 0.1", "boolean:true" },
    { "xs:float(0.1) eq 0.1e0", "boolean:false" },
    { "xs:boolean('true') gt xs:boolean('false')", "boolean:true" },
    { "xs:boolean('1') eq xs:boolean('true')", "boolean:true" },
    { "xs:hexBinary('0a') eq xs:hexBinary('0A')", "boolean:true" },
    { "xs:hexBinary('01') lt xs:hexBinary('02')", "boolean:true" },
    { "xs:hexBinary('01') lt xs:hexBinary('0100')", "boolean:true" },
    { "xs:hexBinary('01') eq xs:base64Binary('AQ==')", "error:XPTY0004" },
    { "xs:anyURI('a') eq 'a'", "boolean:true" },
    { "xs:boolean('1') lt 1", "error:XPTY0004" },

    /* General comparisons */
    { "x/@id = 'x2'", "boolean:true" },
    { "x/@id = ('q', 'x1')", "boolean:true" },
    { "x/@id = 'q'", "boolean:false" },
    { "@a = 1", "boolean:true" },
    { "@a = 2", "boolean:false" },
    { "@a = 'x'", "boolean:false" },
    { "@a != 1", "boolean:false" },
    { "@a < 1.5", "boolean:true" },
    { "@a = xs:boolean('1')", "boolean:true" },
    { "(1, 2) = (2, 3)", "boolean:true" },
    { "(1, 2) != (1, 2)", "boolean:true" },
    { "(1, 2) = (3, 4)", "boolean:false" },
    { "() = 1", "boolean:false" },
    { "1 = ()", "boolean:false" },
    { "x[1] = 1", "error:FORG0001" },
    { "1 = 'a'", "error:XPTY0004" },
    { "x = x", "boolean:true" },
    { "x[1] < x[2]", "boolean:true" },
    { "x[1] > x[2]", "boolean:false" },
    { "x[1] >= x[1]", "boolean:true" },
    { "x[1] <= 'one'", "boolean:true" },
    /* An untyped value is cast to xs:anyURI, which collapses
     * whitespace, but compared as a string with a string */
    { "xs:untypedAtomic(' 1 ') = xs:anyURI('1')", "boolean:true" },
    { "xs:anyURI('1') != xs:untypedAtomic(' 1 ')", "boolean:false" },
    { "xs:untypedAtomic(' 1 ') = '1'", "boolean:false" },
    { "xs:untypedAtomic(' 1 ') = xs:token('1')", "boolean:false" },

    /* Node comparisons */
    { "x[1] is x[1]", "boolean:true" },
    { "x[1] is x[2]", "boolean:false" },
    { "x[1] << x[2]", "boolean:true" },
    { "x[1] >> x[2]", "boolean:false" },
    { "x[2] >> x[1]", "boolean:true" },
    { "@a << x[1]", "boolean:true" },
    { ". << @a", "boolean:true" },
    { "() is x[1]", "" },
    { "x[1] is ()", "" },
    { "x is x[1]", "error:XPTY0004" },
    { "1 is x[1]", "error:XPTY0004" },
    { "x[1] << 1", "error:XPTY0004" },

    /* Ranges */
    { "1 to 3", "integer:1 integer:2 integer:3" },
    { "-1 to 1", "integer:-1 integer:0 integer:1" },
    { "3 to 1", "" },
    { "2 to 2", "integer:2" },
    { "() to 3", "" },
    { "1 to ()", "" },
    { "@a to 2", "integer:1 integer:2" },
    { "1.5 to 2", "error:XPTY0004" },
    { "1 to 2e0", "error:XPTY0004" },
    { "x[1] to 2", "error:FORG0001" },
    { "(1, 2) to 3", "error:XPTY0004" },
    { "(1 to 3)[2]", "integer:2" },
    { "xs:byte(1) to xs:byte(2)", "integer:1 integer:2" },
    { "18446744073709551616 to 18446744073709551617",
      "integer:18446744073709551616 integer:18446744073709551617" },
    { "-18446744073709551617 to -18446744073709551616",
      "integer:-18446744073709551617 integer:-18446744073709551616" },
    { "9223372036854775806 to 9223372036854775808",
      "integer:9223372036854775806 integer:9223372036854775807 "
      "integer:9223372036854775808" },
    { "18446744073709551616 to 18446744073709551616000", "error:XPDY0130" },
    { "18446744073709551617 to 18446744073709551616", "" },

    /* union, intersect, except */
    { "x | z", "e:x#x1 e:x#x2 e:z" },
    { "z | x", "e:x#x1 e:x#x2 e:z" },
    { "x union x", "e:x#x1 e:x#x2" },
    { "@a | x", "a:a e:x#x1 e:x#x2" },
    { "(x, z) intersect x", "e:x#x1 e:x#x2" },
    { "(x, z) except x", "e:z" },
    { "x except x[1]", "e:x#x2" },
    { "//x intersect z/x", "e:x#x3" },
    { "//x except z/x", "e:x#x1 e:x#x2" },
    { "x intersect ()", "" },
    { "() except x", "" },
    { "x except ()", "e:x#x1 e:x#x2" },
    { "z intersect x", "" },
    { "1 | x", "error:XPTY0004" },
    { "x except 1", "error:XPTY0004" },

    /* instance of, treat as */
    { "1 instance of xs:integer", "boolean:true" },
    { "1 instance of xs:decimal", "boolean:true" },
    { "1.0 instance of xs:integer", "boolean:false" },
    { "1 instance of xs:numeric", "boolean:true" },
    { "1e0 instance of xs:numeric", "boolean:true" },
    { "'a' instance of xs:numeric", "boolean:false" },
    { "'a' instance of xs:anyAtomicType", "boolean:true" },
    { "1 instance of xs:error", "boolean:false" },
    { "x instance of element()+", "boolean:true" },
    { "x instance of element()*", "boolean:true" },
    { "x instance of element()", "boolean:false" },
    { "x instance of element()?", "boolean:false" },
    { "x[1] instance of element(x)", "boolean:true" },
    { "x[1] instance of element(z)", "boolean:false" },
    { "@a instance of attribute()", "boolean:true" },
    { "@a instance of xs:untypedAtomic", "boolean:false" },
    { "() instance of empty-sequence()", "boolean:true" },
    { "1 instance of empty-sequence()", "boolean:false" },
    { "(1, 'a') instance of xs:anyAtomicType*", "boolean:true" },
    { "(1, x) instance of xs:anyAtomicType*", "boolean:false" },
    { "(1, x) instance of item()+", "boolean:true" },
    { "() instance of item()?", "boolean:true" },
    { "() instance of item()", "boolean:false" },
    { "() instance of item()+", "boolean:false" },
    { "1 instance of function(*)", "boolean:false" },
    { "1 instance of map(*)", "boolean:false" },
    { "1 treat as xs:integer", "integer:1" },
    { "1 treat as xs:string", "error:XPDY0050" },
    { "x treat as element()+", "e:x#x1 e:x#x2" },
    { "() treat as empty-sequence()", "" },

    /* cast as, castable as */
    { "'12' cast as xs:integer", "integer:12" },
    { "' 12 ' cast as xs:integer", "integer:12" },
    { "'+12' cast as xs:integer", "integer:12" },
    { "'1.5' cast as xs:integer", "error:FORG0001" },
    { "'abc' cast as xs:integer", "error:FORG0001" },
    { "1.9 cast as xs:integer", "integer:1" },
    { "-1.9 cast as xs:integer", "integer:-1" },
    { "1e3 cast as xs:integer", "integer:1000" },
    { "-2.5e0 cast as xs:integer", "integer:-2" },
    { "xs:double('NaN') cast as xs:integer", "error:FOCA0002" },
    { "xs:double('-INF') cast as xs:decimal", "error:FOCA0002" },
    { "(1e300 cast as xs:integer) eq 1e300", "boolean:true" },
    { "(1e19 cast as xs:integer) eq 10000000000000000000",
      "boolean:true" },
    /* A double or float cast to xs:decimal is its exact binary value
     * (F&O 3.1, 19.1.2.3), as in Saxon-HE 12.5 */
    { "1e0 cast as xs:decimal", "decimal:1" },
    { "0.1e0 cast as xs:decimal",
      "decimal:0.1000000000000000055511151231257827021181583404541015625" },
    { "-0.1e0 cast as xs:decimal",
      "decimal:-0.1000000000000000055511151231257827021181583404541015625" },
    { "1.5e-7 cast as xs:decimal",
      "decimal:0.00000014999999999999999321221677388293880284209080855362"
      "117290496826171875" },
    { "-1.5e-7 cast as xs:decimal",
      "decimal:-0.00000014999999999999999321221677388293880284209080855362"
      "117290496826171875" },
    { "1e20 cast as xs:decimal", "decimal:100000000000000000000" },
    { "1e23 cast as xs:decimal", "decimal:99999999999999991611392" },
    { "123.456e1 cast as xs:decimal",
      "decimal:1234.55999999999994543031789362430572509765625" },
    { "1234567.5e0 cast as xs:decimal", "decimal:1234567.5" },
    { "-1234567.5e0 cast as xs:decimal", "decimal:-1234567.5" },
    { "xs:float('1234567.5') cast as xs:decimal", "decimal:1234567.5" },
    { "xs:float('0.1') cast as xs:decimal",
      "decimal:0.100000001490116119384765625" },
    { "xs:decimal(xs:float('-0.1'))",
      "decimal:-0.100000001490116119384765625" },
    { "-0e0 cast as xs:decimal", "decimal:0" },
    { "xs:float('-0') cast as xs:decimal", "decimal:0" },
    { "xs:decimal(0.1e0) eq 0.1, 0.1e0 eq 0.1, 0.1e0 castable as xs:decimal",
      "boolean:false boolean:true boolean:true" },
    { "xs:decimal(0.1e0) cast as xs:integer, xs:decimal(-2.5e0) cast as "
      "xs:integer, xs:decimal(xs:float('1e10')) cast as xs:integer",
      "integer:0 integer:-2 integer:10000000000" },
    /* The smallest subnormal, 2^-1074: 1074 digits after the point,
     * 323 zeros, then 5^1074, which starts 4940656458412465441765687 and
     * ends 19718265533447265625 */
    { "let $s := string(xs:decimal(4.9e-324)) return (string-length($s), "
      "starts-with($s, '0.' || string-join((1 to 323) ! '0') || "
      "'4940656458412465441765687'), ends-with($s, '19718265533447265625'))",
      "integer:1076 boolean:true boolean:true" },
    { "xs:decimal(-4.9e-324) lt 0, xs:decimal(4.9e-324) gt 0",
      "boolean:true boolean:true" },
    /* The largest double, (2^53 - 1) * 2^971: 309 digits */
    { "xs:decimal(1.7976931348623157e308) eq 17976931348623157081452742373170"
      "4356798070567525844996598917476803157260780028538760589558632766878171"
      "5404589535143824642343213268894641827684675467035375169860499105765512"
      "8207624549009038932894407586850845513394230458323690322294816580855933"
      "2123348274797826204144723168738177180919299881250404026184124858368, "
      "string-length(string(xs:decimal(-1.7976931348623157e308)))",
      "boolean:true integer:310" },
    { "1 cast as xs:decimal", "decimal:1" },
    { "1.5 cast as xs:double", "double:1.5" },
    { "xs:double('-1.75e-3') cast as xs:float", "float:-0.00175" },
    { "1e300 cast as xs:float", "float:INF" },
    { "xs:float(1.5) cast as xs:double", "double:1.5" },
    { "'true' cast as xs:boolean", "boolean:true" },
    { "' 1 ' cast as xs:boolean", "boolean:true" },
    { "'0' cast as xs:boolean", "boolean:false" },
    { "'yes' cast as xs:boolean", "error:FORG0001" },
    { "0 cast as xs:boolean", "boolean:false" },
    { "0.5 cast as xs:boolean", "boolean:true" },
    { "xs:double('NaN') cast as xs:boolean", "boolean:false" },
    { "xs:float('0') cast as xs:boolean", "boolean:false" },
    { "xs:boolean('true') cast as xs:integer", "integer:1" },
    { "xs:boolean('false') cast as xs:decimal", "decimal:0" },
    { "xs:boolean('true') cast as xs:double", "double:1" },
    { "xs:boolean('true') cast as xs:float", "float:1" },
    { "300 cast as xs:byte", "error:FORG0001" },
    { "127 cast as xs:byte", "byte:127" },
    { "-128 cast as xs:byte", "byte:-128" },
    { "65535 cast as xs:unsignedShort", "unsignedShort:65535" },
    { "65536 cast as xs:unsignedShort", "error:FORG0001" },
    { "255 cast as xs:unsignedByte", "unsignedByte:255" },
    { "256 cast as xs:unsignedByte", "error:FORG0001" },
    { "-32769 cast as xs:short", "error:FORG0001" },
    { "1.5 cast as xs:short", "short:1" },
    { "-1 cast as xs:unsignedInt", "error:FORG0001" },
    { "4294967295 cast as xs:unsignedInt", "unsignedInt:4294967295" },
    { "18446744073709551615 cast as xs:unsignedLong",
      "unsignedLong:18446744073709551615" },
    { "18446744073709551616 cast as xs:unsignedLong", "error:FORG0001" },
    { "9223372036854775808 cast as xs:long", "error:FORG0001" },
    { "2147483648 cast as xs:int", "error:FORG0001" },
    { "0 cast as xs:positiveInteger", "error:FORG0001" },
    { "0 cast as xs:nonNegativeInteger", "nonNegativeInteger:0" },
    { "0 cast as xs:negativeInteger", "error:FORG0001" },
    { "-0 cast as xs:nonPositiveInteger", "nonPositiveInteger:0" },
    { "xs:byte(1) cast as xs:integer", "integer:1" },
    { "1.5 cast as xs:string", "string:1.5" },
    { "1e6 cast as xs:string", "string:1.0E6" },
    { "1 cast as xs:untypedAtomic", "untypedAtomic:1" },
    { "xs:boolean('1') cast as xs:string", "string:true" },
    { "' a  b ' cast as xs:token", "token:a b" },
    { "' a  b ' cast as xs:normalizedString", "normalizedString: a  b " },
    { "' a  b ' cast as xs:string", "string: a  b " },
    { "'' cast as xs:token", "token:" },
    { "'en-US' cast as xs:language", "language:en-US" },
    { "'x-1a' cast as xs:language", "language:x-1a" },
    { "'toolonglang' cast as xs:language", "error:FORG0001" },
    { "'en-' cast as xs:language", "error:FORG0001" },
    { "'1en' cast as xs:language", "error:FORG0001" },
    { "'a:b' cast as xs:NCName", "error:FORG0001" },
    { "'a:b' cast as xs:Name", "Name:a:b" },
    { "'::' cast as xs:Name", "Name:::" },
    { "'1a' cast as xs:NMTOKEN", "NMTOKEN:1a" },
    { "':.' cast as xs:NMTOKEN", "NMTOKEN::." },
    { "'1a' cast as xs:Name", "error:FORG0001" },
    { "'' cast as xs:NCName", "error:FORG0001" },
    { "'a b' cast as xs:NMTOKEN", "error:FORG0001" },
    { "'id1' cast as xs:ID", "ID:id1" },
    { "'r1' cast as xs:IDREF", "IDREF:r1" },
    { "'e1' cast as xs:ENTITY", "ENTITY:e1" },
    { "12 cast as xs:NCName", "error:FORG0001" },
    { "12 cast as xs:token", "token:12" },
    { "'0aFF' cast as xs:hexBinary", "hexBinary:0AFF" },
    { "'abc' cast as xs:hexBinary", "error:FORG0001" },
    { "'zz' cast as xs:hexBinary", "error:FORG0001" },
    { "'' cast as xs:hexBinary", "hexBinary:" },
    { "'TWFu' cast as xs:base64Binary", "base64Binary:TWFu" },
    { "'TQ==' cast as xs:base64Binary", "base64Binary:TQ==" },
    { "'TWE=' cast as xs:base64Binary", "base64Binary:TWE=" },
    { "' T Q = = ' cast as xs:base64Binary", "base64Binary:TQ==" },
    { "'TR==' cast as xs:base64Binary", "error:FORG0001" },
    { "'TWF=' cast as xs:base64Binary", "error:FORG0001" },
    { "'TQ=' cast as xs:base64Binary", "error:FORG0001" },
    { "'T===' cast as xs:base64Binary", "error:FORG0001" },
    { "'TQ==TQ==' cast as xs:base64Binary", "error:FORG0001" },
    { "'TW*u' cast as xs:base64Binary", "error:FORG0001" },
    { "'' cast as xs:base64Binary", "base64Binary:" },
    { "'+/09' cast as xs:base64Binary", "base64Binary:+/09" },
    { "xs:hexBinary('4d616e') cast as xs:base64Binary", "base64Binary:TWFu" },
    { "xs:base64Binary('TWFu') cast as xs:hexBinary", "hexBinary:4D616E" },
    { "1 cast as xs:hexBinary", "error:XPTY0004" },
    { "xs:hexBinary('01') cast as xs:double", "error:XPTY0004" },
    { "xs:hexBinary('01') cast as xs:decimal", "error:XPTY0004" },
    { "xs:hexBinary('01') cast as xs:boolean", "error:XPTY0004" },
    { "'' cast as xs:NMTOKEN", "error:FORG0001" },
    { "'1e2' cast as xs:double", "double:100" },
    { "'INF' cast as xs:double", "double:INF" },
    { "'+INF' cast as xs:double", "double:INF" },
    { "'-INF' cast as xs:float", "float:-INF" },
    { "'NaN' cast as xs:double", "double:NaN" },
    { "'inf' cast as xs:double", "error:FORG0001" },
    { "'nan' cast as xs:double", "error:FORG0001" },
    { "'0x10' cast as xs:double", "error:FORG0001" },
    { "'1e' cast as xs:double", "error:FORG0001" },
    { "'1e+' cast as xs:double", "error:FORG0001" },
    { "'.' cast as xs:double", "error:FORG0001" },
    { "'' cast as xs:double", "error:FORG0001" },
    { "'.5' cast as xs:double", "double:0.5" },
    { "'5.' cast as xs:double", "double:5" },
    { "'-1.5E+2' cast as xs:double", "double:-150" },
    { "'1e400' cast as xs:double", "double:INF" },
    { "'1.5' cast as xs:float", "float:1.5" },
    { "'.5' cast as xs:decimal", "decimal:0.5" },
    { "'5.' cast as xs:decimal", "decimal:5" },
    { "'1e2' cast as xs:decimal", "error:FORG0001" },
    { "'http://x' cast as xs:anyURI", "anyURI:http://x" },
    { "xs:anyURI('u') cast as xs:string", "string:u" },
    { "xs:anyURI('u') cast as xs:untypedAtomic", "untypedAtomic:u" },
    { "1 cast as xs:anyURI", "error:XPTY0004" },
    { "xs:anyURI('1') cast as xs:integer", "error:XPTY0004" },
    { "'a' cast as xs:QName", "QName:a" },
    { "'2020-01-01' cast as xs:date", "date:2020-01-01" },
    { "1 cast as xs:date", "error:XPTY0004" },
    { "() cast as xs:integer?", "" },
    { "() cast as xs:integer", "error:XPTY0004" },
    { "(1, 2) cast as xs:integer", "error:XPTY0004" },
    { "@a cast as xs:integer", "integer:1" },
    { "x[1] cast as xs:string", "string:one" },
    { "'1' castable as xs:integer", "boolean:true" },
    { "'a' castable as xs:integer", "boolean:false" },
    { "() castable as xs:integer", "boolean:false" },
    { "() castable as xs:integer?", "boolean:true" },
    { "(1, 2) castable as xs:integer", "boolean:false" },
    { "1 castable as xs:date", "boolean:false" },
    { "xs:double('NaN') castable as xs:integer", "boolean:false" },
    { "'2020-01-01' castable as xs:date", "boolean:true" },
    { "'1' cast as xs:numeric", "double:1" },
    { "1 cast as xs:numeric", "integer:1" },
    { "'a' cast as xs:numeric", "error:FORG0001" },
    { "'1' castable as xs:numeric", "boolean:true" },
    { "xs:boolean('1') cast as xs:numeric", "double:1" },
    { "'a b  c' cast as xs:NMTOKENS", "NMTOKEN:a NMTOKEN:b NMTOKEN:c" },
    { "' a ' cast as xs:IDREFS", "IDREF:a" },
    { "'' cast as xs:NMTOKENS", "error:FORG0001" },
    { "1 cast as xs:NMTOKENS", "error:XPTY0004" },
    { "'a 1:' cast as xs:IDREFS", "error:FORG0001" },
    { "'a b' cast as xs:ENTITIES", "ENTITY:a ENTITY:b" },
    { "1 cast as xs:error", "error:FORG0001" },
    { "() cast as xs:error?", "" },
    { "1 castable as xs:error", "boolean:false" },
    { "xs:integer('5')", "integer:5" },
    { "xs:byte(300)", "error:FORG0001" },
    { "xs:integer(())", "" },

    /* Booleans (F&O 3.1, 7) */
    { "true(), fn:false()", "boolean:true boolean:false" },
    { "not(()), not(x), not(0), not(''), not('a')",
      "boolean:true boolean:false boolean:true boolean:true boolean:false" },
    { "not((1, 2))", "error:FORG0006" },
    { "not(1 to 3)", "error:FORG0006" },
    { "boolean(x), boolean(0.0), boolean(xs:double('NaN')), boolean('a')",
      "boolean:true boolean:false boolean:false boolean:true" },
    { "boolean((x, 1))", "boolean:true" },
    { "boolean((1, x))", "error:FORG0006" },
    { "boolean(xs:QName('xs:x'))", "error:FORG0006" },

    /* Accessors (2) */
    { "string(), string(x[1]), string(@a), string(())",
      "string:onetwotail string:one string:1 string:" },
    { "string(1.0e0), string(1e7), string(xs:untypedAtomic('u'))",
      "string:1 string:1.0E7 string:u" },
    { "string(comment()), string(processing-instruction())",
      "string:c string:d" },
    { "string((1, 2))", "error:XPTY0004" },
    { "data(x), data(()), data(@a), data((1, 'a'))",
      "untypedAtomic:one untypedAtomic:two untypedAtomic:1 integer:1 "
      "string:a" },
    { "data(), data(comment())", "untypedAtomic:onetwotail string:c" },
    { "data(1 to 3)", "integer:1 integer:2 integer:3" },

    /* Functions on numeric values (4.4) */
    { "abs(-1), abs(2), abs(-1.5), abs(1.5), abs(-0.0), abs(())",
      "integer:1 integer:2 decimal:1.5 decimal:1.5 decimal:0" },
    { "abs(-1.5e0), abs(xs:float('-2.5')), abs(-0e0), abs(xs:float('-0'))",
      "double:1.5 float:2.5 double:0 float:0" },
    { "abs(xs:double('-INF')), abs(xs:float('-INF')), "
      "abs(xs:double('NaN')), abs(xs:float('NaN'))",
      "double:INF float:INF double:NaN float:NaN" },
    { "abs(xs:byte(-4)), abs(xs:positiveInteger(4)), "
      "abs(xs:negativeInteger(-99999999999999999999))",
      "integer:4 integer:4 integer:99999999999999999999" },
    { "abs(xs:byte(-4)) instance of xs:byte, "
      "abs(xs:unsignedShort(4)) instance of xs:unsignedShort, "
      "abs(xs:short(4)) instance of xs:integer, "
      "abs(xs:decimal(-1)) instance of xs:integer",
      "boolean:false boolean:false boolean:true boolean:false" },
    { "abs(@a), abs(xs:untypedAtomic('-3'))", "double:1 double:3" },
    { "abs('1')", "error:XPTY0004" },
    { "abs((1, 2))", "error:XPTY0004" },
    { "abs(xs:untypedAtomic('a'))", "error:FORG0001" },
    { "ceiling(10.5), ceiling(-10.5), ceiling(0.001), ceiling(-0.001), "
      "ceiling(3), ceiling(xs:byte(-3)), ceiling(())",
      "decimal:11 decimal:-10 decimal:1 decimal:0 integer:3 integer:-3" },
    { "floor(10.5), floor(-10.5), floor(0.001), floor(-0.001), "
      "floor(xs:long(7)), floor(())",
      "decimal:10 decimal:-11 decimal:0 decimal:-1 integer:7" },
    { "ceiling(-0.5e0), ceiling(0.5e0), ceiling(-0e0), floor(-0.5e0), "
      "floor(-0e0), floor(0.5e0), ceiling(1e300), floor(xs:float('-1.5'))",
      "double:-0 double:1 double:-0 double:-1 double:-0 double:0 "
      "double:1.0E300 float:-2" },
    { "ceiling(xs:double('-INF')), floor(xs:float('INF')), "
      "ceiling(xs:double('NaN')), floor(xs:float('NaN'))",
      "double:-INF float:INF double:NaN float:NaN" },
    { "ceiling(1.5) instance of xs:decimal, floor(xs:int(1)) instance of "
      "xs:int, floor(xs:int(1)) instance of xs:integer",
      "boolean:true boolean:false boolean:true" },
    { "round(2.5), round(2.4999), round(-2.5), round(-2.51), round(xs:int(7))",
      "decimal:3 decimal:2 decimal:-2 decimal:-3 integer:7" },
    { "round(1.125, 2), round(xs:decimal('12.345'), 2), round(8452, -2), "
      "round(1234, -2), round(-1250, -2), round(5, -1), round(-5, -1)",
      "decimal:1.13 decimal:12.35 integer:8500 integer:1200 integer:-1200 "
      "integer:10 integer:0" },
    { "round(1.5, 1000000), round(1.5, 99999999999999999999), "
      "round(123, -1000000), round(-5.5, -99999999999999999999), "
      "round(0.05, 1), round(-0.05, 1), round(0.0001, 3)",
      "decimal:1.5 decimal:1.5 integer:0 decimal:0 decimal:0.1 decimal:0 "
      "decimal:0" },
    { "round(2.5e0), round(-2.5e0), round(-0.4e0), round(-0.5e0), "
      "round(-0.6e0), round(0.49999999999999994e0), round(xs:float('-1.5'))",
      "double:3 double:-2 double:-0 double:-0 double:-1 double:0 float:-1" },
    { "round(35.425e0, 2), round(3.1415e0, 2), round(-0.04e0, 1), "
      "round(1.5e0, 1000000), round(1e300, -1000000), "
      "round(-1e300, -1000000), round(1.7976931348623157E308, -308)",
      "double:35.42 double:3.14 double:-0 double:1.5 double:0 double:-0 "
      "double:INF" },
    { "round(4.9e-324, 323), round(4.9e-324, 324), round(4.9e-324, 1074)",
      "double:0 double:4.9E-324 double:4.9E-324" },
    { "round(xs:float('1.25'), 1), round(xs:float('0.05'), 1), "
      "round(xs:float(12345.6), -2), round(xs:float('-0.04'), 1), "
      "round(xs:float('3.4028235E38'), -35)",
      "float:1.3 float:0.1 float:12300 float:-0 float:INF" },
    { "round(()), round((), 2), round(xs:double('NaN'), 2), "
      "round(xs:double('-INF')), round(xs:float('INF'), -3), round(0e0, 2), "
      "round(-0e0, -2)",
      "double:NaN double:-INF float:INF double:0 double:-0" },
    { "round(@a, 1), round(xs:untypedAtomic('2.5'))", "double:1 double:3" },
    { "round(1.5, 1.0)", "error:XPTY0004" },
    { "round(1.5, ())", "error:XPTY0004" },
    { "round((1.5, 2))", "error:XPTY0004" },
    { "round('1')", "error:XPTY0004" },
    { "round(1.5, 1 to 1)", "decimal:1.5" },
    { "round-half-to-even(0.5), round-half-to-even(1.5), "
      "round-half-to-even(2.5), round-half-to-even(-2.5), "
      "round-half-to-even(2.51), round-half-to-even(xs:short(-3))",
      "decimal:0 decimal:2 decimal:2 decimal:-2 decimal:3 integer:-3" },
    { "round-half-to-even(35612.25, -2), round-half-to-even(1.125, 2), "
      "round-half-to-even(1.135, 2), round-half-to-even(xs:byte(-25), -1), "
      "round-half-to-even(-35, -1), round-half-to-even(3.567812, 4294967296)",
      "decimal:35600 decimal:1.12 decimal:1.14 integer:-20 integer:-40 "
      "decimal:3.567812" },
    { "round-half-to-even(2.5e0), round-half-to-even(3.5e0), "
      "round-half-to-even(-0.5e0), round-half-to-even(-1.5e0), "
      "round-half-to-even(3.567812e+3, 2), round-half-to-even(4.7564e-3, 2), "
      "round-half-to-even(12350e0, -2), round-half-to-even(-12450e0, -2)",
      "double:2 double:4 double:-0 double:-2 double:3567.81 double:0 "
      "double:12400 double:-12400" },
    { "round-half-to-even(xs:float('0.05'), 1), "
      "round-half-to-even(xs:float('3.75'), 1), "
      "round-half-to-even(xs:float('-0'), 1), "
      "round-half-to-even(xs:float('150.015'), 2), "
      "round-half-to-even(xs:float('-0.5'))",
      "float:0.1 float:3.8 float:-0 float:150.01 float:-0" },
    { "round-half-to-even(()), round-half-to-even((), -1), "
      "round-half-to-even(xs:double('NaN')), "
      "round-half-to-even(xs:double('-INF'), 2)",
      "double:NaN double:-INF" },
    { "round-half-to-even(1, '1')", "error:XPTY0004" },
    /* A double rounds as its cast to xs:decimal does, since both take
     * the exact value: 35.425e0 and 2.675e0 are just below 35.425 and
     * 2.675. Each pair of value and precision that disagrees is listed */
    { "round(xs:decimal(35.425e0), 2), round(35.425e0, 2), "
      "round-half-to-even(xs:decimal(2.675e0), 2), "
      "round-half-to-even(2.675e0, 2)",
      "decimal:35.42 double:35.42 decimal:2.67 double:2.67" },
    { "for $x in (35.425e0, 2.675e0, 1.005e0, 0.285e0, 1.45e0, 8.345e0, "
      "-0.125e0, 0.5e0, 2.5e0, -2.5e0, 1.15e0, -4.35e0, 0.1e0, 1e22, "
      "123456.785e0, 4.9e-324, -2.2250738585072014e-308, "
      "1.7976931348623157e308, -1.7976931348623157e308, xs:float('0.15'), "
      "xs:float('2.675'), xs:float('-1.25'), xs:float('1.4e-45'), "
      "xs:float('3.4028235e38')), "
      "$p in (-308, -35, -3, -1, 0, 1, 2, 3, 15, 17, 30, 323, 324, 1073, "
      "1074) "
      "return (if ((round(xs:decimal($x), $p) eq round($x, $p)) and "
      "(round-half-to-even(xs:decimal($x), $p) eq "
      "round-half-to-even($x, $p))) then () else $x || ' ' || $p)",
      "" },

    /* Trigonometric and exponential functions (4.8) */
    { "math:pi(), 2 * math:pi()",
      "double:3.141592653589793 double:6.283185307179586" },
    { "math:exp(()), math:exp(0), math:exp(-1), math:exp(xs:double('INF')), "
      "math:exp(xs:double('-INF')), math:exp(1000)",
      "double:1 double:0.36787944117144233 double:INF double:0 double:INF" },
    { "math:exp10(()), math:exp10(0), math:exp10(1), math:exp10(-1), "
      "math:exp10(0.5), math:exp10(xs:double('-INF')), math:exp10(400)",
      "double:1 double:10 double:0.1 double:3.1622776601683795 double:0 "
      "double:INF" },
    { "math:log(()), math:log(0), math:log(-0e0), math:log(-1), math:log(2), "
      "math:log(xs:double('INF')), math:log(xs:double('-INF'))",
      "double:-INF double:-INF double:NaN double:0.6931471805599453 "
      "double:INF double:NaN" },
    { "math:log10(()), math:log10(1e3), math:log10(1e-3), math:log10(0), "
      "math:log10(-1), math:log10(2)",
      "double:3 double:-3 double:-INF double:NaN double:0.3010299956639812" },
    { "math:sqrt(()), math:sqrt(0e0), math:sqrt(-0e0), math:sqrt(2), "
      "math:sqrt(-2), math:sqrt(xs:double('INF')), "
      "math:sqrt(xs:double('-INF')), math:sqrt(1e6)",
      "double:0 double:-0 double:1.4142135623730951 double:NaN double:INF "
      "double:NaN double:1000" },
    { "math:sin(()), math:sin(-0e0), math:sin(xs:double('INF')), "
      "math:cos(()), math:cos(-0e0), math:cos(xs:double('NaN')), "
      "math:tan(()), math:tan(-0e0), math:tan(xs:double('-INF'))",
      "double:-0 double:NaN double:1 double:NaN double:-0 double:NaN" },
    { "math:asin(()), math:asin(-0e0), math:asin(1), math:asin(2), "
      "math:acos(()), math:acos(1), math:acos(-1), math:acos(-1.5), "
      "math:atan(()), math:atan(-0e0), math:atan(xs:double('INF'))",
      "double:-0 double:1.5707963267948966 double:NaN double:0 "
      "double:3.141592653589793 double:NaN double:-0 "
      "double:1.5707963267948966" },
    { "math:atan2(0e0, 0e0), math:atan2(-0e0, 0e0), math:atan2(0e0, -0e0), "
      "math:atan2(-0e0, -1), math:atan2(1, 0), math:atan2(-0e0, 1), "
      "math:atan2(xs:double('NaN'), 1)",
      "double:0 double:-0 double:3.141592653589793 "
      "double:-3.141592653589793 double:1.5707963267948966 double:-0 "
      "double:NaN" },
    { "math:atan2((), 1)", "error:XPTY0004" },
    { "math:sqrt('4')", "error:XPTY0004" },
    { "math:sqrt(xs:untypedAtomic('a'))", "error:FORG0001" },
    { "math:pow((), 93.7), math:pow(2, 3), math:pow(-2, 3), math:pow(2, -3), "
      "math:pow(-2, -3), math:pow(0, 0), math:pow(xs:double('NaN'), 0), "
      "math:pow(-0e0, 3), math:pow(-0e0, -3), math:pow(0, -4)",
      "double:8 double:-8 double:0.125 double:-0.125 double:1 double:1 "
      "double:-0 double:-INF double:INF" },
    { "math:pow(-0e0, -3.0e0), math:pow(-0e0, -3.1e0), "
      "math:pow(-0e0, 3.1e0), math:pow(-1, xs:double('INF')), "
      "math:pow(1, xs:double('NaN')), math:pow(-2.5e0, 2.00000001e0), "
      "math:pow(16, 0.25e0), math:pow(-2.5e0, 2.0e0)",
      "double:-INF double:INF double:0 double:1 double:1 double:NaN "
      "double:2 double:6.25" },
    { "math:pow(-1, 9007199254740993), math:pow(-1, 9007199254740992), "
      "math:pow(-1, 99999999999999999999999), "
      "math:pow(-1, -99999999999999999998), "
      "math:pow(2, 99999999999999999999), "
      "math:pow(-2, 99999999999999999999), "
      "math:pow(-0.5e0, 99999999999999999999), "
      "math:pow(-0e0, -99999999999999999999)",
      "double:-1 double:1 double:-1 double:1 double:INF double:-INF "
      "double:-0 double:-INF" },
    { "math:pow(xs:double('-INF'), 3), math:pow(xs:double('-INF'), -3), "
      "math:pow(xs:double('-INF'), 2), "
      "math:pow(xs:double('NaN'), 99999999999999999999)",
      "double:-INF double:-0 double:INF double:NaN" },
    { "math:pow(-2, xs:byte(3)), math:pow(-2, 3.0), "
      "math:pow(2, xs:float(0.5)), math:pow(@a, 2), "
      "math:pow(2, xs:untypedAtomic('3'))",
      "double:-8 double:-8 double:1.4142135623730951 double:1 double:8" },
    { "math:pow(2, ())", "error:XPTY0004" },
    { "math:pow(2, 'a')", "error:XPTY0004" },

    /* Numbers (4.5.1) */
    { "number('12'), number(' 1.5e1 '), number(true()), number(@a)",
      "double:12 double:15 double:1 double:1" },
    { "number('a'), number(()), number(), number(xs:anyURI('1'))",
      "double:NaN double:NaN double:NaN double:NaN" },
    { "number(x[1]), number(1 to 1), number(xs:float(1.5))",
      "double:NaN double:1 double:1.5" },
    { "number((1, 2))", "error:XPTY0004" },
    { "number(x)", "error:XPTY0004" },

    /* Assembling and disassembling strings (5.2) */
    { "codepoints-to-string((66, 65, 67, 72)), codepoints-to-string(()), "
      "string-to-codepoints(codepoints-to-string((233, 2309, 65537, "
      "1114111, 9))), codepoints-to-string(65 to 67)",
      "string:BACH string: integer:233 integer:2309 integer:65537 "
      "integer:1114111 integer:9 string:ABC" },
    { "codepoints-to-string(0)", "error:FOCH0001" },
    { "codepoints-to-string((65, 55296))", "error:FOCH0001" },
    { "codepoints-to-string(65534)", "error:FOCH0001" },
    { "codepoints-to-string(1114112)", "error:FOCH0001" },
    { "codepoints-to-string(-1)", "error:FOCH0001" },
    { "codepoints-to-string(-4294967231)", "error:FOCH0001" },
    { "codepoints-to-string(99999999999999999999)", "error:FOCH0001" },
    { "codepoints-to-string('a')", "error:XPTY0004" },
    { "string-to-codepoints('Th\xc3\xa9r\xc3\xa8se'), "
      "string-to-codepoints(''), string-to-codepoints(()), "
      "string-to-codepoints(@a)",
      "integer:84 integer:104 integer:233 integer:114 integer:232 "
      "integer:115 integer:101 integer:49" },

    /* Comparing strings (5.3) */
    { "compare('abc', 'abc'), compare('abc', 'abd'), compare('b', 'abc'), "
      "compare('', 'a'), compare((), 'a'), compare('a', ()), "
      "compare(x[1], 'one'), compare(xs:anyURI('a'), 'a')",
      "integer:0 integer:-1 integer:1 integer:-1 integer:0 integer:0" },
    { "compare('\xef\xbf\xbd', '\xf0\x90\x80\x80'), "
      "compare('\xc3\xa9', 'z'), "
      "compare('a', 'b', "
      "'http://www.w3.org/2005/xpath-functions/collation/codepoint')",
      "integer:-1 integer:1 integer:-1" },
    { "compare((), 'a', 'collation/codepoint')", "error:FOCH0002" },
    { "compare('a', 'a', 'http://example.com/collation')", "error:FOCH0002" },

    /* UCA URIs fall back to the codepoint collation unless they say
     * fallback=no (5.3.3) */
    { "compare('b', 'a', " UCA "'), compare('a', 'B', " UCA "?'), "
      "compare('a', 'B', " UCA "?lang=en;strength=primary'), "
      "compare('a', 'b', " UCA "?lang=en;'), "
      "compare('a', 'b', " UCA "?numeric=unknown;;keyword=x;version=')",
      "integer:1 integer:1 integer:1 integer:-1 integer:-1" },
    { "compare('a', 'b', " UCA "?fallback=yes'), "
      "compare('a', 'b', " UCA "?fallback=no;fallback=yes'), "
      "compare('a', 'b', " UCA "?fallback=maybe'), "
      "compare('a', 'b', " UCA "?fallback=No'), "
      "contains('aB', 'B', " UCA "?lang=de')",
      "integer:-1 integer:-1 integer:-1 integer:-1 boolean:true" },
    { "compare('a', 'b', " UCA "?fallback=no')", "error:FOCH0002" },
    { "compare('a', 'b', " UCA "?fallback=yes;lang=en;fallback=no')",
      "error:FOCH0002" },
    { "compare((), 'a', " UCA "?strength=primary;fallback=no')",
      "error:FOCH0002" },
    { "compare('a', 'b', " UCA "?lang')", "error:FOCH0002" },
    { "compare('a', 'b', " UCA "?lang=en;=x')", "error:FOCH0002" },
    { "compare('a', 'b', " UCA "x')", "error:FOCH0002" },
    { "compare('a', 'b', " UCA "/?lang=en')", "error:FOCH0002" },

    /* The HTML ASCII case-insensitive collation (5.3.4) */
    { "compare('a', 'A', " HTML_ASCII "), "
      "compare('abc', 'ABD', " HTML_ASCII "), "
      "compare('Z', 'a', " HTML_ASCII "), compare('[', 'a', " HTML_ASCII "), "
      "compare('\xc3\x81', '\xc3\xa1', " HTML_ASCII "), "
      "compare((), 'a', " HTML_ASCII ")",
      "integer:0 integer:-1 integer:1 integer:-1 integer:-1" },
    { "contains('iNPut', 'pu', " HTML_ASCII "), "
      "contains('iNPut', 'PUx', " HTML_ASCII "), "
      "contains('aaAB', 'AAb', " HTML_ASCII "), "
      "contains('\xc3\x81', '\xc3\xa1', " HTML_ASCII "), "
      "starts-with('Input', 'iN', " HTML_ASCII "), "
      "starts-with('In', 'iNput', " HTML_ASCII "), "
      "ends-with('inPUT', 'Put', " HTML_ASCII "), "
      "ends-with('inPUT', 'Pat', " HTML_ASCII ")",
      "boolean:true boolean:false boolean:true boolean:false boolean:true "
      "boolean:false boolean:true boolean:false" },
    { "substring-before('aXbXc', 'xB', " HTML_ASCII "), "
      "substring-after('aXbXc', 'xB', " HTML_ASCII "), "
      "substring-after('aXbXc', 'xx', " HTML_ASCII "), "
      "contains-token('red GREEN', 'green', " HTML_ASCII "), "
      "contains-token('a\xc3\x81', 'A\xc3\xa1', " HTML_ASCII "), "
      "starts-with('a', 'A')",
      "string:a string:Xc string: boolean:true boolean:false "
      "boolean:false" },
    { "codepoint-equal('abcd', 'abcd'), codepoint-equal('abcd', 'abcd '), "
      "codepoint-equal('', ''), codepoint-equal('', ()), "
      "codepoint-equal((), ())",
      "boolean:true boolean:false boolean:true" },
    { "contains-token('red green blue ', 'red'), "
      "contains-token(('red', 'green', 'blue'), ' red '), "
      "contains-token('red, green, blue', 'red'), contains-token((), 'a'), "
      "contains-token('a b', ' '), contains-token('a b', 'a b'), "
      "contains-token('a\tb', 'b'), contains-token(x, 'two')",
      "boolean:true boolean:true boolean:false boolean:false "
      "boolean:false boolean:false boolean:true boolean:true" },
    { "contains-token('a', 'a', "
      "'http://www.w3.org/2005/xpath-functions/collation/codepoint')",
      "boolean:true" },
    { "contains-token('a', 'a', 'html-ascii-case-insensitive')",
      "error:FOCH0002" },

    /* Functions on string values (5.4) */
    { "concat('un', 'grateful'), concat('a', (), 1, 2.5, true(), x[1], "
      "xs:untypedAtomic('u')), concat(1e0, xs:float('INF'), "
      "xs:hexBinary('0a')), concat((), ())",
      "string:ungrateful string:a12.5trueoneu string:1INF0A string:" },
    { "concat((1, 2), 'a')", "error:XPTY0004" },
    { "concat('a')", "error:XPST0017" },
    { "string-join(1 to 9), string-join((), 'x'), string-join(x, '-'), "
      "string-join('a', '-'), string-join((1, 'b', 2.5), '')",
      "string:123456789 string: string:one-two string:a string:1b2.5" },
    { "string-join(1 to 5, ', ')", "string:1, 2, 3, 4, 5" },
    { "string-join((1, 2), ())", "error:XPTY0004" },
    { "substring('motor car', 6), substring('metadata', 4, 3), "
      "substring('12345', 1.5, 2.6), substring('12345', 0, 3), "
      "substring('12345', 5, -3), substring('12345', -3, 5)",
      "string: car string:ada string:234 string:12 string: string:1" },
    { "substring('12345', 0 div 0e0, 3), substring('12345', 1, 0 div 0e0), "
      "substring((), 1, 3), substring('12345', -42, 1 div 0e0), "
      "substring('12345', -1 div 0e0, 1 div 0e0), "
      "substring('12345', 1 div 0e0), substring('12345', 0 div 0e0)",
      "string: string: string: string:12345 string: string: string:" },
    { "substring('12345', 2.5), substring('12345', -0.5, 2), "
      "substring('12345', 0.49999999999999994e0, 1), "
      "substring('12345', -1 div 0e0), substring('12345', 3, 1e300)",
      "string:345 string:1 string: string:12345 string:345" },
    { "string-to-codepoints(substring('a\xf0\x90\x80\x80" "b', 2, 1)), "
      "substring(x[1], 2), substring(@a, 1)",
      "integer:65536 string:ne string:1" },
    { "substring('abc', 'a')", "error:XPTY0004" },
    { "substring('abc', x[1])", "error:FORG0001" },
    { "string-length('Harp'), string-length(()), string-length(''), "
      "string-length(), string-length(x[2]), "
      "string-length('a\xf0\x90\x80\x80\xc3\xa9')",
      "integer:4 integer:0 integer:0 integer:10 integer:3 integer:3" },
    { "string-length(1)", "error:XPTY0004" },
    { "normalize-space('  a  b\t\n\rc  '), normalize-space(()), "
      "normalize-space('   '), x ! normalize-space(), "
      "string-length(normalize-space(' a\xc2\xa0" "b '))",
      "string:a b c string: string: string:one string:two integer:3" },
    { "translate('bar', 'abc', 'ABC'), translate('--aaa--', 'abc-', 'ABC'), "
      "translate('abcdabc', 'abc', 'AB'), translate('abc', '', 'x'), "
      "translate((), 'a', 'b'), translate('aba', 'aa', 'xy')",
      "string:BAr string:AAA string:ABdAB string:abc string: string:xbx" },
    { "string-to-codepoints(translate('abc', 'b', '\xf0\x90\x80\x80')), "
      "translate('a\xf0\x90\x80\x80" "c', '\xf0\x90\x80\x80', 'b'), "
      "translate('cba', 'abcabc', 'xyzuvw'), translate('abab', 'aba', 'x'), "
      "translate('a\xe2\x82\xac', '\xe2\x82\xac\xe2\x82\xac" "a', "
      "'\xf0\x90\x80\x80')",
      "integer:97 integer:65536 integer:99 string:abc string:zyx "
      "string:xx string:\xf0\x90\x80\x80" },
    /* Full case mappings, which may change the length; no final sigma */
    { "upper-case('abCd0'), lower-case('ABc!D'), upper-case(()), "
      "lower-case(()), upper-case(''), upper-case('\xc3\x9f'), "
      "string-length(upper-case('stra\xc3\x9f" "e')), "
      "string-to-codepoints(lower-case('\xc4\xb0')), "
      "lower-case('\xce\x9f\xce\xa3'), upper-case('\xef\xac\x83'), "
      "lower-case(upper-case('\xc4\xb1'))",
      "string:ABCD0 string:abc!d string: string: string: string:SS "
      "integer:7 integer:105 integer:775 string:\xce\xbf\xcf\x83 "
      "string:FFI string:i" },
    { "upper-case(1)", "error:XPTY0004" },
    { "lower-case(('a', 'b'))", "error:XPTY0004" },
    /* The form is upper-case(normalize-space($form)); the empty one
     * leaves the string as it is */
    { "string-to-codepoints(normalize-unicode('A\xcc\x8a')), "
      "string-to-codepoints(normalize-unicode('\xc3\x85', 'NFD')), "
      "normalize-unicode('\xef\xac\x81', ' nfkc '), "
      "string-to-codepoints(normalize-unicode('\xef\xac\x81', 'NFKD')), "
      "normalize-unicode('A\xcc\x8a', '') eq 'A\xcc\x8a', "
      "normalize-unicode('A\xcc\x8a', ' \t') eq 'A\xcc\x8a', "
      "normalize-unicode('\xef\xac\x81', 'NfC') eq '\xef\xac\x81', "
      "normalize-unicode(()), normalize-unicode((), 'NFD'), "
      "normalize-unicode('', 'NFKD')",
      "integer:197 integer:65 integer:778 string:fi integer:102 integer:105 "
      "boolean:true boolean:true boolean:true string: string: string:" },
    { "normalize-unicode('a', 'FULLY-NORMALIZED')", "error:FOCH0003" },
    { "normalize-unicode('a', 'NF C')", "error:FOCH0003" },
    { "normalize-unicode('a', 'nfc2')", "error:FOCH0003" },
    { "normalize-unicode('a', 'NF')", "error:FOCH0003" },
    { "normalize-unicode('a', ())", "error:XPTY0004" },
    /* The empty sequence gives the empty string, whatever the form */
    { "normalize-unicode((), 'x')", "string:" },

    /* Substring matching (5.5) */
    { "contains('tattoo', 'tat'), contains('tattoo', 'ttt'), "
      "contains('', ()), contains((), ''), contains('abc', ''), "
      "contains('', 'a'), contains('abababc', 'ababc'), "
      "contains('aaab', 'aab'), contains('ab', 'abc')",
      "boolean:true boolean:false boolean:true boolean:true boolean:true "
      "boolean:false boolean:true boolean:true boolean:false" },
    { "starts-with('tattoo', 'tat'), starts-with('tattoo', 'att'), "
      "starts-with((), ()), starts-with('a', ''), starts-with('', 'a'), "
      "starts-with('a', 'ab')",
      "boolean:true boolean:false boolean:true boolean:true boolean:false "
      "boolean:false" },
    { "ends-with('tattoo', 'too'), ends-with('tattoo', 'atto'), "
      "ends-with((), ()), ends-with('a', ''), ends-with('', 'a'), "
      "ends-with('a', 'ba')",
      "boolean:true boolean:false boolean:true boolean:true boolean:false "
      "boolean:false" },
    { "substring-before('tattoo', 'attoo'), "
      "substring-before('tattoo', 'tatto'), substring-before('abc', ''), "
      "substring-before((), ()), substring-before('abc', 'x'), "
      "substring-before('abcbc', 'bc')",
      "string:t string: string: string: string: string:a" },
    { "substring-after('tattoo', 'tat'), "
      "substring-after('tattoo', 'tattoo'), substring-after('abc', ''), "
      "substring-after((), ()), substring-after('abc', 'x'), "
      "substring-after('abcbc', 'bc')",
      "string:too string: string:abc string: string: string:bc" },
    { "contains('a', 'a', "
      "'http://www.w3.org/2005/xpath-functions/collation/codepoint'), "
      "substring-after('ab', 'a', "
      "'http://www.w3.org/2005/xpath-functions/collation/codepoint')",
      "boolean:true string:b" },
    { "starts-with('a', 'a', " UCA "?fallback=no')", "error:FOCH0002" },
    { "ends-with('a', 'a', '')", "error:FOCH0002" },
    { "substring-before('a', 'a', 'x')", "error:FOCH0002" },
    { "contains('a', 'a', ())", "error:XPTY0004" },

    /* Splitting strings (5.6.5) */
    { "tokenize(' red green\tblue  '), tokenize(''), tokenize(()), "
      "tokenize('   '), tokenize('a'), tokenize(x[2])",
      "string:red string:green string:blue string:a string:two" },

    /* Regular expressions: the examples of F&O 3.1, 5.6.2 to 5.6.5 */
    { "matches('helloworld', 'hello world', 'x'), "
      "matches('helloworld', 'hello[ ]world', 'x'), "
      "matches('hello world', 'hello\\ sworld', 'x'), "
      "matches('hello world', 'hello world', 'x')",
      "boolean:true boolean:false boolean:true boolean:false" },
    { "tokenize('12.3.5.6', '.', 'q'), replace('a\\b\\c', '\\', '\\\\', 'q'), "
      "replace('a/b/c', '/', '$', 'q'), matches('abcd', '.*', 'q'), "
      "matches('Mr. B. Obama', 'B. OBAMA', 'iq')",
      "string:12 string:3 string:5 string:6 string:a\\\\b\\\\c "
      "string:a$b$c boolean:false boolean:true" },
    { "matches('abracadabra', 'bra'), matches('abracadabra', '^a.*a$'), "
      "matches('abracadabra', '^bra')",
      "boolean:true boolean:true boolean:false" },
    { "let $poem := '\nKaum hat dies der Hahn gesehen,\n"
      "F\xc3\xa4ngt er auch schon an zu kr\xc3\xa4hen:\n"
      "Kikeriki! Kikikerikih!!\nTak, tak, tak! - da kommen sie.\n' "
      "return (matches($poem, 'Kaum.*kr\xc3\xa4hen'), "
      "matches($poem, 'Kaum.*kr\xc3\xa4hen', 's'), "
      "matches($poem, '^Kaum.*gesehen,$', 'm'), "
      "matches($poem, '^Kaum.*gesehen,$'), matches($poem, 'kiki', 'i'))",
      "boolean:false boolean:true boolean:true boolean:false "
      "boolean:true" },
    { "replace('abracadabra', 'bra', '*'), "
      "replace('abracadabra', 'a.*a', '*'), "
      "replace('abracadabra', 'a.*?a', '*'), replace('abracadabra', 'a', ''), "
      "replace('abracadabra', 'a(.)', 'a$1$1'), replace('AAAA', 'A+', 'b'), "
      "replace('AAAA', 'A+?', 'b'), "
      "replace('darted', '^(.*?)d(.*)$', '$1c$2'), "
      "replace('abcd', '(ab)|(a)', '[1=$1][2=$2]')",
      "string:a*cada* string:* string:*c*bra string:brcdbr "
      "string:abbraccaddabbra string:b string:bbbb string:carted "
      "string:[1=ab][2=]cd" },
    { "replace('abracadabra', '.*?', '$1')", "error:FORX0003" },
    { "tokenize('The cat sat on the mat', '\\s+'), "
      "tokenize(' red green blue ', '\\s+'), "
      "tokenize('1, 15, 24, 50', ',\\s*'), "
      "tokenize('1,15,,24,50,', ',')",
      "string:The string:cat string:sat string:on string:the string:mat "
      "string: string:red string:green string:blue string: "
      "string:1 string:15 string:24 string:50 "
      "string:1 string:15 string: string:24 string:50 string:" },
    { "tokenize('abba', '.?')", "error:FORX0003" },
    { "tokenize('Some unparsed <br> HTML <BR> text', '\\s*<br>\\s*', 'i'), "
      "tokenize('abracadabra', '(ab)|(a)')",
      "string:Some unparsed string:HTML string:text "
      "string: string:r string:c string:d string:r string:" },
    /* $N takes the most digits that name a group, or 9 at least, and
     * the digits after it are text; a group that took no part, or a
     * number above the groups up to 9, is the empty string */
    { "replace('abc', '(b)', '[$10]'), replace('abc', 'b', '[$1]'), "
      "replace('abc', '(b)', '[$05]'), replace('abc', 'b', '[$0|$00]'), "
      "replace('ab', '(a)|(b)', '[$2]'), "
      "replace('abcdefghijk', '(a)(b)(c)(d)(e)(f)(g)(h)(i)(j)', "
      "'$10|$11|$010|$100')",
      "string:a[b0]c string:a[]c string:a[]c string:a[b|b]c "
      "string:[][b] string:j|a1|j|j0k" },
    { "replace('a$b\\c', '[$\\\\]', '\\\\\\$'), "
      "replace('abc', 'b', '\\$1\\\\2')",
      "string:a\\$b\\$c string:a$1\\2c" },
    { "replace('a', 'a', '$')", "error:FORX0004" },
    { "replace('a', 'a', 'x$y')", "error:FORX0004" },
    { "replace('a', 'a', '\\')", "error:FORX0004" },
    { "replace('a', 'a', '\\n')", "error:FORX0004" },
    /* Raised without a match too */
    { "replace('a', 'b', '$')", "error:FORX0004" },
    /* q: the replacement as it is */
    { "replace('a.b', '.', '$1\\', 'q'), replace('a.b', '.', '$1', 'qi')",
      "string:a$1\\b string:a$1b" },
    { "replace('abc', '', 'x')", "error:FORX0003" },
    { "replace('abc', 'x*', 'y')", "error:FORX0003" },
    { "replace('abc', '^$', 'y')", "error:FORX0003" },
    { "tokenize('a\nb', '^', 'm')", "error:FORX0003" },
    { "tokenize('a\nb', '$', 'm')", "error:FORX0003" },
    /* Whatever the input */
    { "replace((), '', 'x')", "error:FORX0003" },
    { "tokenize((), 'a*')", "error:FORX0003" },
    { "tokenize('', 'a?')", "error:FORX0003" },
    /* Separators at the ends, and next to each other */
    { "tokenize(',a,,b,', ','), count(tokenize(',', ',')), "
      "tokenize('a', ','), tokenize('aXbXXc', 'X+')",
      "string: string:a string: string:b string: integer:2 string:a "
      "string:a string:b string:c" },
    /* The empty sequence is the empty string */
    { "matches((), 'a'), matches((), '^$'), replace((), 'a', 'b'), "
      "tokenize((), 'a'), tokenize('', 'a'), count(replace((), 'a', 'b'))",
      "boolean:false boolean:true string: integer:1" },
    { "matches('ABC', 'b'), matches('ABC', 'b', 'i'), "
      "matches('\xe2\x84\xaa', '[a-z]', 'i'), replace('Kak', 'K', 'x', 'i'), "
      "tokenize('aXbxc', 'x', 'i')",
      "boolean:false boolean:true boolean:true string:xax string:a "
      "string:b string:c" },
    { "matches('a\nb', '^b$', 'm'), matches('a\nb', '^b$'), "
      "matches('a\nb', 'a.b'), matches('a\nb', 'a.b', 's')",
      "boolean:true boolean:false boolean:false boolean:true" },
    /* Back-references run on the backtracking matcher */
    { "matches('abab', '^(ab)\\1$'), matches('abba', '^(ab)\\1$'), "
      "replace('aa bb cd', '(.)\\1', '<$1>'), tokenize('xaaybbz', '(.)\\1'), "
      "matches('Mum', '^([md])[aeiou]\\1$', 'i')",
      "boolean:true boolean:false string:<a> <b> cd string:x string:y "
      "string:z boolean:true" },
    /* Too long to match where the program would be too large to build */
    { "matches('aaa', 'a{2147483647}')", "boolean:false" },
    { "matches(x[1], 'n'), replace(x[1], '(o)(n)', '$2$1'), "
      "tokenize(x[2], 'w'), tokenize(@a, '1')",
      "boolean:true string:noe string:t string:o string: string:" },
    { "matches('a', '(')", "error:FORX0002" },
    { "matches('a', 'a', 'z')", "error:FORX0001" },
    { "replace('a', '\\p{IsNoSuchBlock}', 'b')", "error:FORX0002" },
    { "tokenize('a', 'a', 'Q')", "error:FORX0001" },
    { "matches('a', ())", "error:XPTY0004" },
    { "replace('a', 'a', ())", "error:XPTY0004" },
    { "tokenize('a', 'a', ())", "error:XPTY0004" },

    /* Functions on URIs (6) */
    { "encode-for-uri('http://www.example.com/00/Weather/CA/"
      "Los%20Angeles#ocean')",
      "string:http%3A%2F%2Fwww.example.com%2F00%2FWeather%2FCA%2F"
      "Los%2520Angeles%23ocean" },
    { "concat('http://www.example.com/', encode-for-uri('~b\xc3\xa9"
      "b\xc3\xa9')), encode-for-uri('100% organic'), encode-for-uri(()), "
      "encode-for-uri('AZaz09-_.~'), encode-for-uri('\xf0\x90\x80\x80'), "
      "encode-for-uri(' !*'), encode-for-uri(xs:anyURI('a b'))",
      "string:http://www.example.com/~b%C3%A9b%C3%A9 string:100%25%20organic "
      "string: string:AZaz09-_.~ string:%F0%90%80%80 string:%20%21%2A "
      "string:a%20b" },
    { "encode-for-uri(1)", "error:XPTY0004" },
    { "iri-to-uri('http://www.example.com/00/Weather/CA/"
      "Los%20Angeles#ocean'), "
      "iri-to-uri('http://www.example.com/~b\xc3\xa9" "b\xc3\xa9'), "
      "iri-to-uri('My Documents'), iri-to-uri('My%20Documents'), "
      "iri-to-uri(())",
      "string:http://www.example.com/00/Weather/CA/Los%20Angeles#ocean "
      "string:http://www.example.com/~b%C3%A9b%C3%A9 "
      "string:My%20Documents string:My%20Documents string:" },
    { "iri-to-uri('<>\"{}|\\^`'), "
      "iri-to-uri(codepoints-to-string((9, 10, 13, 127))), "
      "iri-to-uri('!#$&()*+,/:;=?@[]~%'), iri-to-uri(x[1])",
      "string:%3C%3E%22%7B%7D%7C%5C%5E%60 string:%09%0A%0D%7F "
      "string:!#$&()*+,/:;=?@[]~% string:one" },
    { "escape-html-uri('http://www.example.com/00/Weather/CA/"
      "Los Angeles#ocean')",
      "string:http://www.example.com/00/Weather/CA/Los Angeles#ocean" },
    { "escape-html-uri('~b\xc3\xa9'), escape-html-uri(()), "
      "escape-html-uri(codepoints-to-string((9, 127, 32, 126))), "
      "escape-html-uri('<%>\"')",
      "string:~b%C3%A9 string: string:%09%7F ~ string:<%>\"" },

    /* Errors (3.1.1) */
    { "error()", "error:FOER0000" },
    { "error(())", "error:FOER0000" },
    { "error((), 'boom')", "error:FOER0000" },
    { "error((), 'boom', (1, x))", "error:FOER0000" },
    { "if (x) then 1 else error()", "integer:1" },
    { "error(1)", "error:XPTY0004" },
    { "error(@a)", "error:XPTY0117" },
    { "error((), 1)", "error:XPTY0004" },
    { "error((), ())", "error:XPTY0004" },

    /* Sequences (14.1) */
    { "empty(()), empty(y), empty(x), exists(()), exists(x)",
      "boolean:true boolean:true boolean:false boolean:false boolean:true" },
    { "exists(1 to 100000000000), empty(1 to 100000000000)",
      "boolean:true boolean:false" },
    { "head((1, 2, 3)), head(()), head(x), head(1 to 100000000000)",
      "integer:1 e:x#x1 integer:1" },
    { "tail((1, 2, 3)), tail(5), tail(()), tail(1 to 3)",
      "integer:2 integer:3 integer:2 integer:3" },
    { "count(tail(1 to 10000000000)), tail(x)", "integer:9999999999 e:x#x2" },
    { "reverse((1, 'a', x[1])), reverse(()), reverse(1 to 3), reverse(7)",
      "e:x#x1 string:a integer:1 integer:3 integer:2 integer:1 integer:7" },
    { "reverse(x)", "e:x#x2 e:x#x1" },
    { "reverse(1 to 100000000000)", "error:XPDY0130" },
    { "subsequence((1, 2, 3, 4, 5), 2), subsequence((1, 2, 3, 4, 5), 2, 2)",
      "integer:2 integer:3 integer:4 integer:5 integer:2 integer:3" },
    { "subsequence(1 to 5, 1.5, 2), subsequence(1 to 5, 2.5, 1.5)",
      "integer:2 integer:3 integer:3 integer:4" },
    { "subsequence((1, 2, 3), 0), subsequence((1, 2, 3), -1, 3)",
      "integer:1 integer:2 integer:3 integer:1" },
    { "subsequence((1, 2, 3), -0.5), subsequence((1, 2, 3), 2.4999)",
      "integer:1 integer:2 integer:3 integer:2 integer:3" },
    { "subsequence((1, 2, 3), xs:double('NaN')), "
      "subsequence((1, 2, 3), 1, xs:double('NaN')), "
      "subsequence((1, 2, 3), xs:double('INF')), "
      "subsequence((1, 2, 3), xs:double('-INF'), xs:double('INF')), "
      "subsequence((1, 2, 3), 4), subsequence((1, 2, 3), 2, 0), "
      "subsequence((1, 2, 3), 2, -1), subsequence((), 1)", "" },
    { "subsequence((1, 2, 3), xs:double('-INF')), "
      "subsequence((1, 2, 3), 2, xs:double('INF'))",
      "integer:1 integer:2 integer:3 integer:2 integer:3" },
    { "subsequence((1, 2, 3), -1e300, 1e300), subsequence((1, 2), 1e300)",
      "" },
    { "subsequence(1 to 10000000000, 9999999999)",
      "integer:9999999999 integer:10000000000" },
    { "count(subsequence(1 to 10000000000, 2, 5000000000))",
      "integer:5000000000" },
    { "subsequence(x, @a), subsequence(x, 2, xs:float(1))",
      "e:x#x1 e:x#x2 e:x#x2" },
    { "subsequence((1, 2), '1')", "error:XPTY0004" },
    { "subsequence((1, 2), ())", "error:XPTY0004" },
    { "subsequence((1, 2), (1, 2))", "error:XPTY0004" },
    { "subsequence((1, 2), xs:untypedAtomic('a'))", "error:FORG0001" },
    { "remove((1, 2, 3), 2), remove((1, 2), 0), remove((1, 2), 3)",
      "integer:1 integer:3 integer:1 integer:2 integer:1 integer:2" },
    { "remove(1 to 3, 1), remove(1 to 3, 3), remove(1 to 3, 2)",
      "integer:2 integer:3 integer:1 integer:2 integer:1 integer:3" },
    { "remove((), 1), remove((1, 2), 99999999999999999999), "
      "remove((1, 2), -99999999999999999999)",
      "integer:1 integer:2 integer:1 integer:2" },
    { "remove(x, @a), count(remove(1 to 10000000000, 1))",
      "e:x#x2 integer:9999999999" },
    { "remove((1, 2), 1.0)", "error:XPTY0004" },
    { "insert-before((1, 2, 3), 2, ('a', 'b'))",
      "integer:1 string:a string:b integer:2 integer:3" },
    { "insert-before((1, 2), 0, 'a'), insert-before((1, 2), 3, 'b')",
      "string:a integer:1 integer:2 integer:1 integer:2 string:b" },
    { "insert-before((1, 2), 99999999999999999999, 'a'), "
      "insert-before(1 to 2, -99999999999999999999, 0)",
      "integer:1 integer:2 string:a integer:0 integer:1 integer:2" },
    { "insert-before((), 5, x), insert-before(x, 1, ())",
      "e:x#x1 e:x#x2 e:x#x1 e:x#x2" },
    { "insert-before((1, 2), (), 3)", "error:XPTY0004" },

    /* Comparing values in sequences (14.2) */
    { "distinct-values((1, 2.0, 3, 2, 1e0, xs:float(1))), "
      "distinct-values(()), distinct-values(1 to 3), distinct-values(x)",
      "integer:1 decimal:2 integer:3 integer:1 integer:2 integer:3 "
      "untypedAtomic:one untypedAtomic:two" },
    { "distinct-values(('a', xs:untypedAtomic('a'), xs:anyURI('a'), 'b', "
      "'A')), distinct-values(('a', 'A', 'b'), " HTML_ASCII ")",
      "string:a string:b string:A string:a string:b" },
    { "distinct-values((xs:double('NaN'), xs:float('NaN'), 0e0, -0e0, "
      "xs:float('-0'), 0)), distinct-values((true(), 1, 'true', false(), "
      "true()))",
      "double:NaN double:0 boolean:true integer:1 string:true "
      "boolean:false" },
    { "distinct-values((xs:hexBinary('0A'), xs:base64Binary('Cg=='), "
      "xs:hexBinary('0a')))", "hexBinary:0A base64Binary:Cg==" },
    /* eq is not transitive across numeric types; a decimal rounds to
     * one float directly and to the one below through xs:double */
    { "distinct-values((0.1, 0.1e0, xs:float(0.1))), "
      "distinct-values((xs:float(0.1), 0.1e0, 0.1)), "
      "count(distinct-values((xs:float('1.00000011920928955078125'), "
      "1.0000000596046447762579867379"
      "88403547205962240695953369140625))), "
      "count(distinct-values((xs:float('1.00000011920928955078125'), "
      "xs:double(1.00000005960464477625798673"
      "7988403547205962240695953369140625)))), "
      "distinct-values((1, 1.0, xs:byte(1), 10000000000000000000001, "
      "1e22)) instance of xs:integer+",
      "decimal:0.1 float:0.1 double:0.1 integer:1 integer:2 "
      "boolean:true" },
    /* Many distinct numbers that share their nearest float or double
     * take linear time: quadratic, these took minutes */
    { "count(distinct-values((1 to 100000) ! "
      "(1e0 + . * 2.220446049250313e-16))), "
      "count(distinct-values((1 to 100000) ! "
      "(1 + . div 1000000000000000000000000))), "
      "count(distinct-values((1 to 100000) ! "
      "(. + 1000000000000000000000000000000000000000)))",
      "integer:100000 integer:100000 integer:100000" },
    /* The hash seed differs between calls, the result doesn't: the
     * first of each value, in input order */
    { "let $s := (1 to 5000) ! ('v' || .), "
      "$u := (1 to 5000) ! ('V' || .), "
      "$n := (1 to 5000) ! (. + 0.5) return "
      "(deep-equal(distinct-values(($s, reverse($s), $u, $s)), ($s, $u)), "
      "deep-equal(distinct-values(($s, $u), " HTML_ASCII "), $s), "
      "deep-equal(distinct-values(($n, $n ! xs:double(.), "
      "(1 to 5000) ! xs:float(.), 1 to 5000)), "
      "($n, (1 to 5000) ! xs:float(.))), "
      "deep-equal(distinct-values(($s, $s)), distinct-values(($s, $s))))",
      "boolean:true boolean:true boolean:true boolean:true" },
    { "distinct-values(1, 'x')", "error:FOCH0002" },
    { "index-of((10, 20, 30, 30, 20, 10), 20), index-of((10, 20), 35), "
      "index-of(('a', 'sport', 'and', 'a', 'pastime'), 'a')",
      "integer:2 integer:5 integer:1 integer:4" },
    { "index-of((1, 'a', 1.0, 1e0, xs:untypedAtomic('1')), 1), "
      "index-of(xs:double('NaN'), xs:double('NaN')), index-of(x, 'two'), "
      "index-of(1 to 5, 4), index-of(('a', 'A'), 'a', " HTML_ASCII ")",
      "integer:1 integer:3 integer:4 integer:2 integer:4 integer:1 "
      "integer:2" },
    { "index-of((1, 2), (1, 2))", "error:XPTY0004" },
    { "index-of((1, 2), 1, 'x')", "error:FOCH0002" },
    { "deep-equal((1, 'a'), (1e0, xs:untypedAtomic('a'))), "
      "deep-equal((), ()), deep-equal(1, ()), "
      "deep-equal(xs:double('NaN'), xs:float('NaN')), deep-equal(1, '1'), "
      "deep-equal(x, x), deep-equal(x[1], x[2]), deep-equal(x[1], 'one')",
      "boolean:true boolean:true boolean:false boolean:true boolean:false "
      "boolean:true boolean:false boolean:false" },
    { "deep-equal(/, /), deep-equal(@a, @a), deep-equal(comment(), "
      "comment()), deep-equal(x[1]/text(), x[1]/text()), "
      "deep-equal('a', 'A', " HTML_ASCII "), deep-equal('a', 'A')",
      "boolean:true boolean:true boolean:true boolean:true boolean:true "
      "boolean:false" },
    { "deep-equal(1, 1, 'x')", "error:FOCH0002" },

    /* Cardinality and counting (14.3, 14.4.1) */
    { "exactly-one(1), zero-or-one(()), zero-or-one(x[1]), "
      "one-or-more(1 to 2)",
      "integer:1 e:x#x1 integer:1 integer:2" },
    { "exactly-one(())", "error:FORG0005" },
    { "exactly-one(x)", "error:FORG0005" },
    { "zero-or-one(1 to 2)", "error:FORG0003" },
    { "one-or-more(())", "error:FORG0004" },
    { "count(()), count(x), count(//x), count((1, 2, 3)[. > 1])",
      "integer:0 integer:2 integer:3 integer:2" },
    { "count(1 to 10000000000)", "integer:10000000000" },
    { "count(-9223372036854775808 to 9223372036854775806)",
      "integer:18446744073709551615" },

    /* Aggregate functions (14.4) */
    { "sum((1, 2, 3)), sum(()), sum((), ()), sum((), 'z'), sum((1, 2), 'z')",
      "integer:6 integer:0 string:z integer:3" },
    { "sum((1, 2.5)), sum((1, 2e0)), sum((1, xs:float(2))), "
      "sum((xs:float(1), 2e0))",
      "decimal:3.5 double:3 float:3 double:3" },
    { "sum(xs:byte(1)), sum(xs:byte(1)) instance of xs:byte, "
      "sum((xs:byte(1), xs:byte(2))) instance of xs:byte",
      "byte:1 boolean:true boolean:false" },
    { "sum((@a, 2)), sum(xs:untypedAtomic('1.5')), sum(@a)",
      "double:3 double:1.5 double:1" },
    { "sum((1, xs:double('NaN'))), sum((xs:double('INF'), "
      "xs:double('-INF'))), sum((-0e0, -0e0)), sum(-0e0), "
      "sum((xs:float('NaN'), 1))",
      "double:NaN double:NaN double:-0 double:-0 float:NaN" },
    { "sum(1 to 10), sum(1 to 10000000000), sum(-5 to 5), "
      "sum(9223372036854775806 to 9223372036854775807), "
      "sum(-9223372036854775808 to 9223372036854775806), sum(7 to 7)",
      "integer:55 integer:50000000005000000000 integer:0 "
      "integer:18446744073709551613 integer:-18446744073709551615 "
      "integer:7" },
    { "sum(('a', 1))", "error:FORG0006" },
    { "sum((1, 'a'))", "error:FORG0006" },
    { "sum('a')", "error:FORG0006" },
    { "sum((true(), 1))", "error:FORG0006" },
    { "sum(xs:untypedAtomic('a'))", "error:FORG0001" },
    { "sum(x)", "error:FORG0001" },
    { "avg((3, 4, 5)), avg(()), avg((1, 2)), avg(xs:byte(4)), "
      "avg((1, 2, 2)) eq 5 div 3",
      "decimal:4 decimal:1.5 decimal:4 boolean:true" },
    { "avg(1 to 4), avg(1 to 10000000000), "
      "avg(-9223372036854775808 to 9223372036854775806), avg(-3 to 4), "
      "avg(3 to 3)",
      "decimal:2.5 decimal:5000000000.5 decimal:-1 decimal:0.5 "
      "decimal:3" },
    { "avg((1, 2e0)), avg((xs:float('INF'), xs:float('-INF'))), "
      "avg((3, 4, xs:float('NaN'))), avg((@a, 2)), avg(xs:float(1))",
      "double:1.5 float:NaN float:NaN double:1.5 float:1" },
    { "avg(('a', 1))", "error:FORG0006" },
    { "avg(true())", "error:FORG0006" },
    { "avg(xs:untypedAtomic('a'))", "error:FORG0001" },
    { "min((3, 4, 5)), max((3, 4, 5)), min(()), max(()), "
      "min(1 to 10000000000), max(1 to 10000000000), min(5 to 5)",
      "integer:3 integer:5 integer:1 integer:10000000000 integer:5" },
    { "max((xs:integer(5), xs:float(5.0), xs:double(0))), "
      "min((xs:integer(5), xs:float(5), xs:double(10))), "
      "min((1, xs:float(2))), max((2.5, xs:float(1))), "
      "max((1, 2.5)), min((1, 2.5))",
      "double:5 double:5 float:1 float:2.5 decimal:2.5 integer:1" },
    { "min((xs:byte(3), 5)) instance of xs:byte, max((@a, 0)), "
      "min(xs:untypedAtomic('2')), max(xs:short(4))",
      "boolean:true double:1 double:2 short:4" },
    { "min((1, xs:double('NaN'))), max((xs:double('NaN'), 1)), "
      "min((xs:float('NaN'), 1)), max((xs:float('NaN'), 1e0)), "
      "min(xs:double('NaN'))",
      "double:NaN double:NaN float:NaN double:NaN double:NaN" },
    { "min((true(), false())), max((false(), true())), max(false())",
      "boolean:false boolean:true boolean:false" },
    { "max((xs:hexBinary('0A'), xs:hexBinary('0B'))), "
      "min((xs:base64Binary('AQ=='), xs:base64Binary('AA==')))",
      "hexBinary:0B base64Binary:AA==" },
    { "min((1, 'a'))", "error:FORG0006" },
    { "max(('a', 1))", "error:FORG0006" },
    { "min((true(), 1))", "error:FORG0006" },
    { "max((xs:hexBinary('0A'), xs:base64Binary('AA==')))",
      "error:FORG0006" },
    { "min(('b', 'a', 'c')), max(('b', 'a', 'c')), "
      "min(('b', xs:anyURI('a'))), max((xs:anyURI('a'), xs:anyURI('b'))), "
      "max((xs:token('z'), xs:anyURI('a'))), max(('a', xs:anyURI('b')))",
      "string:a string:c string:a anyURI:b token:z string:b" },
    { "max(('a', 'B')), max(('a', 'B'), " HTML_ASCII "), "
      "min(('a', 'B'), " HTML_ASCII "), "
      "max((xs:anyURI('a'), xs:anyURI('B')), " HTML_ASCII "), "
      "min((1, 2), " HTML_ASCII ")",
      "string:a string:B string:a anyURI:a integer:1" },
    { "min(('a', xs:untypedAtomic('1')))", "error:FORG0006" },
    { "max((xs:anyURI('a'), true()))", "error:FORG0006" },
    { "max(('a', 'b'), 'x')", "error:FOCH0002" },
    { "min(xs:untypedAtomic('a'))", "error:FORG0001" },
    { "max(x)", "error:FORG0001" },

    /* The focus (15) */
    { "position(), last()", "integer:1 integer:1" },
    { "(5, 6, 7)[position() = last()], x[last()], x[position() < 2]",
      "integer:7 e:x#x2 e:x#x1" },
    { "(1 to 5)[position() > 3], *[last() - 1]",
      "integer:4 integer:5 e:x#x2" },
    { "x/position(), x/last()", "integer:1 integer:2 integer:2 integer:2" },
    /* The default collation (15.7) is the one calls without a
     * collation argument use */
    { "default-collation(), compare('a', 'b', default-collation()), "
      "compare('a', 'B', default-collation())",
      "string:http://www.w3.org/2005/xpath-functions/collation/codepoint "
      "integer:-1 integer:1" },

    /* String concatenation (XPath 3.1, 3.6) */
    { "'a' || 'b', () || 'b', 1 || 2.5, x[1] || x[2], 1e0 || ''",
      "string:ab string:b string:12.5 string:onetwo string:1" },
    { "'a' || (1, 2)", "error:XPTY0004" },
    { "'a' || x", "error:XPTY0004" },
    { "'' || ()", "string:" },

    /* Simple map (3.15) */
    { "(1, 2, 3) ! (. * 2)", "integer:2 integer:4 integer:6" },
    { "x ! @id", "a:id a:id" },
    { "(x[2], x[1], x[2]) ! .", "e:x#x2 e:x#x1 e:x#x2" },
    { "x ! (y, .)", "e:x#x1 e:y e:x#x2" },
    { "(1 to 3) ! position(), (1 to 3) ! last()",
      "integer:1 integer:2 integer:3 integer:3 integer:3 integer:3" },
    { "() ! 1, 1 ! . ! (. + 1), x ! 1", "integer:2 integer:1 integer:1" },
    { "(1, 2) ! x", "error:XPTY0020" },

    /* Arrows (3.16) */
    { "(1, 2, 3) => count(), (1, 2, 3) => subsequence(2)",
      "integer:3 integer:2 integer:3" },
    { "x => reverse(), 'a' => string(), 2 => xs:double()",
      "e:x#x2 e:x#x1 string:a double:2" },
    { "(1, 2) => exactly-one()", "error:FORG0005" },

    /* Named function references (3.1.6) */
    { "upper-case#1", "function:fn:upper-case#1" },
    { "upper-case#1('a'), fn:upper-case#1('b')", "string:A string:B" },
    { "concat#3, concat#3('a', 'b', 'c')",
      "function:fn:concat#3 string:abc" },
    { "math:sqrt#1(4)", "double:2" },
    { "count#1", "function:fn:count#1" },
    { "xs:date#1", "function:xs:date#1" },
    { "xs:integer#1('12'), xs:integer#1(())", "integer:12" },
    { "xs:integer#1((1, 2))", "error:XPTY0004" },
    { "xs:integer#1('x')", "error:FORG0001" },
    { "xs:integer#1(upper-case#1)", "error:FOTY0013" },
    { "xs:NMTOKENS#1(' a b ')", "NMTOKEN:a NMTOKEN:b" },
    { "xs:numeric#1(x[1]/@id)", "error:FORG0001" },
    { "xs:numeric#1('1') instance of xs:double", "boolean:true" },
    { "xs:QName#1('xs:integer')", "QName:xs:integer" },
    { "xs:QName#1('nope:x')", "error:FONS0004" },
    /* The context of a focus-dependent function is where the reference
     * is evaluated, not where the function is called */
    { "let $f := name#0 return x ! $f()", "string:r string:r" },
    { "(x ! position#0)[2](), (x ! last#0)[1]()", "integer:2 integer:2" },
    { "(x ! name#0) ! .()", "string:x string:x" },
    { "function() { name#0 }()()", "error:XPDY0002" },
    { "exists(function() { position#0 }())", "boolean:true" },
    { "function-lookup(xs:QName('fn:name'), 0)()", "string:r" },
    /* fn:id#1 and fn:id(?) capture the node whose document they search
     * (F&O 3.1, 14.5.1); the id attributes here are not IDs */
    { "let $f := id(?) return z ! $f('x1'), id#1('x1')", "" },
    { "function() { id(?) }()('x1')", "error:XPDY0002" },
    { "function() { id#1 }()('x1')", "error:XPDY0002" },

    /* Inline functions (3.1.7) */
    { "function($a) { $a + 1 }(1), function() { 2 }(), function() {}()",
      "integer:2 integer:2" },
    { "function($a, $b) { $a - $b }(5, 3)", "integer:2" },
    { "function($a) { $a }", "function:#1" },
    { "function($a as xs:double) { $a }(1)", "double:1" },
    { "function($a as xs:string) { $a }(x[1]/@id)", "string:x1" },
    { "function($a as xs:integer) as xs:integer { $a }('1')",
      "error:XPTY0004" },
    { "function($a as xs:integer+) { count($a) }(())", "error:XPTY0004" },
    { "function($a as element()) { $a }(1)", "error:XPTY0004" },
    { "function($a as element(x)) { $a }(x[1])", "e:x#x1" },
    { "function($a as element(y)) { $a }(x[1])", "error:XPTY0004" },
    { "function($a as attribute()*) { $a }(@*)", "a:a" },
    { "function($a) as xs:double { $a }(1)", "double:1" },
    { "function($a) as xs:string { $a }(1)", "error:XPTY0004" },
    { "function() as empty-sequence() { () }()", "" },
    { "function() as empty-sequence() { 1 }()", "error:XPTY0004" },
    { "let $x := x return function() as element()+ { $x }()",
      "e:x#x1 e:x#x2" },
    { "function() as element()+ { x }()", "error:XPDY0002" },
    { "function() { . }()", "error:XPDY0002" },
    { "function() { position() }()", "error:XPDY0002" },
    /* Variables are captured by value where the function is made */
    { "let $x := 1, $f := function() { $x } return let $x := 2 return $f()",
      "integer:1" },
    { "(for $i in 1 to 3 return function() { $i * 10 }) ! .()",
      "integer:10 integer:20 integer:30" },
    { "let $a := 1 return function($b) { function($c) { $a + $b + $c } }"
      "(2)(3)", "integer:6" },
    { "let $f := function($f, $n) { if ($n le 1) then 1 "
      "else $n * $f($f, $n - 1) } return $f($f, 5)", "integer:120" },
    { "let $f := function($f, $n) { $f($f, $n + 1) } return $f($f, 0)",
      "error:XPDY0130" },
    { "let $x := x return function() { $x[2] }()", "e:x#x2" },
    { "let $f := function($x) { x } return $f(1)", "error:XPDY0002" },

    /* Dynamic function calls (3.2.2) */
    { "(upper-case#1)('a'), (upper-case#1, 1)[1]('b')",
      "string:A string:B" },
    { "(1)(2)", "error:XPTY0004" },
    { "()(1)", "error:XPTY0004" },
    { "(upper-case#1, lower-case#1)('a')", "error:XPTY0004" },
    { "upper-case#1()", "error:XPTY0004" },
    { "(x[1])(1)", "error:XPTY0004" },
    /* The function is checked before the arguments are evaluated */
    { "upper-case#1(error(), 1)", "error:XPTY0004" },
    { "upper-case#1(error())", "error:FOER0000" },
    { "upper-case#1(1)", "error:XPTY0004" },
    { "let $f := substring#2 return $f('abc', @a)", "string:abc" },
    { "let $f := substring#2 return $f('abc', x[1]/@a)", "error:XPTY0004" },

    /* Partial function application (3.1.5.1) */
    { "substring(?, 2)", "function:#1" },
    { "substring(?, 2)('hello'), substring('hello', ?)(3)",
      "string:ello string:llo" },
    { "substring(?, 2, ?)('hello', 2)", "string:el" },
    { "concat(?, ?, 'c')('a', 'b')", "string:abc" },
    { "function-arity(substring(?, 2, ?)), function-name(substring(?, 2))",
      "integer:2" },
    { "xs:integer(?)('5'), function-name(xs:integer(?))", "integer:5" },
    { "count(?)((1, 2))", "integer:2" },
    { "substring(?, ?, ?)(?, 2, ?)('hello', 3)", "string:ell" },
    { "let $f := function($a, $b) { $a || $b } return $f('a', ?)('b')",
      "string:ab" },
    { "let $f := substring#2 return $f(?, ?)('abc', 2)", "string:bc" },
    /* Fixed arguments are converted when the function is made */
    { "substring(?, 'x')", "error:XPTY0004" },
    { "let $f := function($a as xs:integer, $b) { $b } return $f('1', ?)",
      "error:XPTY0004" },
    { "let $f := function($a as xs:double, $b) { $a } return $f(1, ?)(2)",
      "double:1" },
    { "('abc' => substring(?))(2)", "string:bc" },
    { "upper-case(?)(1)", "error:XPTY0004" },
    /* A partial application of a partial application: the fixed
     * arguments of both, and the types of the original */
    { "concat(?, ?, 'c')(?, 'b')('a'), "
      "function-arity(substring(?, ?, ?)(?, 2, ?)), "
      "function-name(substring(?, ?, ?)(?, 2, ?))", "string:abc integer:2" },
    { "substring(?, ?, ?)(?, 2, ?)(?, 'x')", "error:XPTY0004" },
    { "let $p := substring(?, ?, ?)(?, 2, ?)(?, 2) return "
      "($p('hello'), $p instance of function(xs:string?) as xs:string, "
      "$p instance of function(item()) as xs:string)",
      "string:el boolean:true boolean:false" },
    { "let $f := function($a as xs:integer, $b, $c) { $a + $b + $c } "
      "return $f(?, 2, ?)('1', ?)", "error:XPTY0004" },
    { "let $f := function($a as xs:integer, $b, $c) { $a + $b + $c } "
      "return $f(?, 2, ?)(?, 3)(1)", "integer:6" },

    /* Arrows to function expressions (3.16) */
    { "'a' => (upper-case#1)()", "string:A" },
    { "let $f := substring#2 return 'abc' => $f(2)", "string:bc" },
    { "'a' => (1)()", "error:XPTY0004" },
    { "error() => (1)()", "error:XPTY0004" },
    { "'a' => (upper-case#1)(1)", "error:XPTY0004" },

    /* Function coercion (3.1.5.3) */
    { "function($f as function(xs:string) as xs:string) { $f('a') }"
      "(upper-case#1)", "string:A" },
    /* The coerced function takes xs:string, not xs:string? */
    { "function($f as function(xs:string) as xs:string) { $f(()) }"
      "(upper-case#1)", "error:XPTY0004" },
    { "function($f as function(xs:string) as xs:integer) { $f('a') }"
      "(upper-case#1)", "error:XPTY0004" },
    { "function($f as function(xs:double) as item()) { $f(1) }"
      "(function($a) { $a })", "double:1" },
    /* Another arity fails at once, without a call */
    { "function($f as function() as item()) { 1 }(upper-case#1)",
      "error:XPTY0004" },
    { "function($f as function(*)) { $f('a') }(upper-case#1)",
      "string:A" },
    { "function($f as function(xs:string) as xs:string) "
      "{ function-name($f), function-arity($f) }(upper-case#1)",
      "QName:fn:upper-case integer:1" },
    { "function($f as function(xs:string) as xs:string) { $f }"
      "(upper-case#1)", "function:fn:upper-case#1" },
    /* A coerced function of a coerced function has the name of the
     * original, if it has one */
    { "let $id := function($f as function(xs:string) as xs:string) { $f } "
      "return (function-name($id($id(upper-case#1))), "
      "function-name($id($id(upper-case(?)))), $id($id(upper-case#1))('a'))",
      "QName:fn:upper-case string:A" },
    { "function($f as (function(xs:string) as xs:string)?) { $f }(())",
      "" },
    { "function($f as function(xs:string) as xs:string) { 1 }(1)",
      "error:XPTY0004" },

    /* Function tests (2.5.5.7) and their subtypes (2.5.6.2) */
    { "upper-case#1 instance of function(*), 1 instance of function(*)",
      "boolean:true boolean:false" },
    { "upper-case#1 instance of function(xs:string?) as xs:string, "
      "upper-case#1 instance of function(xs:string) as xs:string, "
      "upper-case#1 instance of function(xs:string?) as xs:string?",
      "boolean:true boolean:true boolean:true" },
    { "upper-case#1 instance of function(item()) as xs:string, "
      "upper-case#1 instance of function(xs:string?) as xs:integer, "
      "upper-case#1 instance of function(xs:string, xs:string) as item()",
      "boolean:false boolean:false boolean:false" },
    { "function($a as xs:decimal) as xs:integer { 1 } instance of "
      "function(xs:integer) as xs:decimal", "boolean:true" },
    { "function($a) { $a } instance of function(xs:integer) as xs:integer",
      "boolean:false" },
    { "function($a) as xs:integer { 1 } instance of "
      "function(xs:integer) as xs:integer", "boolean:true" },
    { "function($a as node()) as item() { 1 } instance of "
      "function(element()) as item()", "boolean:true" },
    { "function($a as element(x)) as item() { 1 } instance of "
      "function(element()) as item()", "boolean:false" },
    { "function($a as element(x)) as item() { 1 } instance of "
      "function(element(x)) as item()", "boolean:true" },
    { "function($f as function(*)) { 1 } instance of "
      "function(function(xs:string) as xs:string) as item()*",
      "boolean:true" },
    { "function($f as function(xs:string) as xs:string) { 1 } instance of "
      "function(function(xs:string?) as xs:string) as item()*",
      "boolean:true" },
    { "function($f as function(xs:string?) as xs:string) { 1 } instance of "
      "function(function(xs:string) as xs:string) as item()*",
      "boolean:false" },
    { "function() as empty-sequence() { () } instance of "
      "function() as xs:integer?", "boolean:true" },
    /* xs:error has no values: xs:error is a subtype of every type, and
     * xs:error? is empty-sequence() (2.5.6.1) */
    { "xs:error#1 instance of function(xs:anyAtomicType?) as "
      "empty-sequence(), "
      "function() as xs:error { 1 } instance of function() as xs:string, "
      "function() as xs:error? { () } instance of function() as xs:string, "
      "function($a as xs:error?) { 1 } instance of "
      "function(empty-sequence()) as item()*",
      "boolean:true boolean:true boolean:false boolean:true" },
    /* Map and array tests: map(K, V) is a function(xs:anyAtomicType)
     * as V?, array(X) a function(xs:integer) as X (2.5.6.2) */
    { "function($m as map(xs:decimal, xs:string+)) { 1 } instance of "
      "function(map(xs:integer, xs:string)) as item()*, "
      "function($m as map(xs:integer, xs:string)) { 1 } instance of "
      "function(map(xs:decimal, xs:string)) as item()*, "
      "function($m as map(*)) { 1 } instance of "
      "function(map(xs:string, item())) as item()*, "
      "function($m as map(xs:string, item())) { 1 } instance of "
      "function(map(*)) as item()*",
      "boolean:true boolean:false boolean:true boolean:false" },
    { "function($m as function(xs:anyAtomicType) as item()*) { 1 } "
      "instance of function(map(xs:integer, xs:string)) as item()*, "
      "function($m as function(xs:string) as xs:string?) { 1 } "
      "instance of function(map(xs:integer, xs:string)) as item()*, "
      "function($m as function(xs:integer) as xs:string) { 1 } "
      "instance of function(map(xs:integer, xs:string)) as item()*",
      "boolean:true boolean:true boolean:false" },
    { "function($a as array(xs:integer)) { 1 } instance of "
      "function(array(xs:byte)) as item()*, "
      "function($a as array(xs:byte)) { 1 } instance of "
      "function(array(xs:integer)) as item()*, "
      "function($a as function(xs:byte) as xs:integer) { 1 } instance of "
      "function(array(xs:integer)) as item()*, "
      "function($a as function(xs:integer) as xs:byte) { 1 } instance of "
      "function(array(xs:integer)) as item()*, "
      "function($a as function(*)) { 1 } instance of "
      "function(array(*)) as item()*",
      "boolean:true boolean:false boolean:true boolean:false "
      "boolean:true" },
    { "xs:integer#1 instance of function(xs:anyAtomicType?) as xs:integer?, "
      "xs:NMTOKENS#1 instance of function(xs:anyAtomicType?) as "
      "xs:NMTOKEN*, xs:NMTOKENS#1 instance of function(item()) as item()*",
      "boolean:true boolean:true boolean:false" },
    { "concat#3 instance of function(xs:anyAtomicType?, "
      "xs:anyAtomicType?, xs:anyAtomicType?) as xs:string",
      "boolean:true" },
    { "substring(?, 1) instance of function(xs:string?) as xs:string, "
      "substring(?, 1) instance of function(xs:string?, item()) as item()",
      "boolean:true boolean:false" },
    { "abs#1 instance of function(xs:numeric?) as xs:numeric?, "
      "abs#1 instance of function(xs:integer) as xs:numeric?, "
      "abs#1 instance of function(xs:numeric?) as xs:integer?",
      "boolean:true boolean:true boolean:false" },
    { "upper-case#1 treat as function(xs:integer) as item()",
      "error:XPDY0050" },
    { "(upper-case#1 treat as function(*))('a')", "string:A" },

    /* Other operations on function items (2.4) */
    { "count(upper-case#1), exists(upper-case#1), empty(upper-case#1), "
      "head((upper-case#1, 1)), reverse((1, upper-case#1))",
      "integer:1 boolean:true boolean:false function:fn:upper-case#1 "
      "function:fn:upper-case#1 integer:1" },
    { "data(upper-case#1)", "error:FOTY0013" },
    { "upper-case#1 + 1", "error:FOTY0013" },
    { "upper-case#1 = 1", "error:FOTY0013" },
    { "true#0 = ()", "error:FOTY0013" },
    { "upper-case#1 eq 1", "error:FOTY0013" },
    { "upper-case#1 || 'a'", "error:FOTY0013" },
    { "upper-case#1 cast as xs:string", "error:FOTY0013" },
    { "upper-case#1 castable as xs:string", "error:FOTY0013" },
    { "string(true#0)", "error:FOTY0014" },
    { "string-length(true#0)", "error:FOTY0013" },
    { "boolean(true#0)", "error:FORG0006" },
    { "if (true#0) then 1 else 2", "error:FORG0006" },
    { "(1, 2, 3)[true#0]", "error:FORG0006" },
    { "boolean((x[1], true#0))", "boolean:true" },
    { "deep-equal(true#0, 1)", "error:FOTY0015" },
    { "deep-equal(1, true#0)", "error:FOTY0015" },
    { "deep-equal(true#0, true#0)", "error:FOTY0015" },
    { "deep-equal((), true#0), deep-equal((1, true#0), (2, true#0))",
      "boolean:false boolean:false" },
    { "true#0 is x[1]", "error:XPTY0004" },
    { "true#0 << x[1]", "error:XPTY0004" },
    { "true#0 | x", "error:XPTY0004" },
    { "true#0/x", "error:XPTY0019" },
    { "x/true#0", "function:fn:true#0 function:fn:true#0" },
    { "x/(., true#0)", "error:XPTY0018" },
    { "name(true#0)", "error:XPTY0004" },
    { "for $f in (true#0, false#0) return $f()",
      "boolean:true boolean:false" },

    /* Functions on functions (F&O 3.1, 16.1) */
    { "function-name(upper-case#1), function-name(xs:numeric#1)",
      "QName:fn:upper-case QName:xs:numeric" },
    { "function-name(function($a) { $a })", "" },
    { "namespace-uri-from-QName(function-name(math:pi#0)), "
      "prefix-from-QName(function-name(math:pi#0))",
      "anyURI:http://www.w3.org/2005/xpath-functions/math NCName:math" },
    { "prefix-from-QName(function-name(Q{http://www.w3.org/2005/"
      "xpath-functions}abs#1))", "NCName:fn" },
    { "function-arity(upper-case#1), function-arity(concat#5), "
      "function-arity(function() { 1 })",
      "integer:1 integer:5 integer:0" },
    { "function-arity(1)", "error:XPTY0004" },
    { "function-lookup(xs:QName('fn:concat'), 3)('a', 'b', 'c')",
      "string:abc" },
    { "function-lookup(xs:QName('fn:substring'), 2)",
      "function:fn:substring#2" },
    { "function-lookup(xs:QName('fn:substring'), 4), "
      "function-lookup(xs:QName('fn:substring'), -1), "
      "function-lookup(xs:QName('fn:concat'), 1), "
      "function-lookup(QName('urn:x', 'f'), 0)", "" },
    { "function-lookup(xs:QName('fn:substring'), "
      "9223372036854775808999)", "" },
    { "function-lookup(xs:QName('fn:concat'), 9223372036854775808999)",
      "error:FOAR0002" },
    { "function-lookup(xs:QName('xs:integer'), 1)('7'), "
      "function-lookup(xs:QName('xs:integer'), 2)", "integer:7" },
    { "function-lookup(xs:QName('xs:NOTATION'), 1), "
      "function-lookup(xs:QName('xs:anyAtomicType'), 1), "
      "function-lookup(xs:QName('xs:anySimpleType'), 1)", "" },
    { "function-lookup(xs:QName('xs:QName'), 1)('fn:abs')",
      "QName:fn:abs" },
    { "function-lookup(xs:QName('fn:abs'), 1.0)", "error:XPTY0004" },
    { "function-lookup((), 1)", "error:XPTY0004" },
    /* The lookup captures the focus where it is called */
    { "let $fl := function-lookup#2 return "
      "$fl(xs:QName('fn:position'), 0)()", "integer:1" },
    { "let $f := function-lookup(xs:QName('fn:position'), 0) "
      "return x ! $f()", "integer:1 integer:1" },

    /* fn:for-each (F&O 3.1, 16.2.1): one call per item, in order */
    { "for-each(1 to 3, function($x) { $x * 2 })",
      "integer:2 integer:4 integer:6" },
    { "for-each(1 to 3, function($x) { 1 to $x })",
      "integer:1 integer:1 integer:2 integer:1 integer:2 integer:3" },
    { "for-each(('a', 'b'), upper-case#1), for-each(x, name#1)",
      "string:A string:B string:x string:x" },
    { "for-each#2", "function:fn:for-each#2" },
    { "for-each#2((1, -2), abs#1), (1, 2) => for-each(function($x) "
      "{ -$x })", "integer:1 integer:2 integer:-1 integer:-2" },
    { "for-each((1, 2), substring('abc', ?, 1))", "string:a string:b" },
    { "for-each((), function($x) { error() })", "" },
    /* The item's own parameter and result types are converted */
    { "for-each(xs:untypedAtomic('5'), function($x as xs:integer) "
      "{ $x * 2 })", "integer:10" },
    { "for-each(5, function($x as xs:double) { $x instance of "
      "xs:double })", "boolean:true" },
    { "for-each((1, 'a'), function($x as xs:integer) { $x })",
      "error:XPTY0004" },
    { "for-each('a', abs#1)", "error:XPTY0004" },
    { "for-each(1 to 3, function($x) as xs:string { $x })",
      "error:XPTY0004" },
    /* The arity is checked before any call, also for empty input */
    { "for-each(1, function() { 1 })", "error:XPTY0004" },
    { "for-each((), function() { 1 })", "error:XPTY0004" },
    { "for-each(1 to 2, (upper-case#1, lower-case#1))", "error:XPTY0004" },
    { "for-each((), ())", "error:XPTY0004" },
    { "for-each(1, 1)", "error:XPTY0004" },
    /* Eager: every call is made, and errors come in input order */
    { "for-each((1, 0), function($x) { 1 idiv $x })[1]",
      "error:FOAR0001" },
    { "for-each((0, 'a'), function($x) { 1 idiv $x })", "error:FOAR0001" },
    { "for-each(('a', 0), function($x) { 1 idiv $x })", "error:XPTY0004" },

    /* fn:filter (16.2.2): the result converted to one xs:boolean */
    { "filter(1 to 10, function($x) { $x mod 3 = 0 })",
      "integer:3 integer:6 integer:9" },
    { "filter(x, function($x) { $x/@id = 'x2' })", "e:x#x2" },
    { "filter(('a', 'b'), function($s as xs:string) as xs:boolean "
      "{ $s = 'b' })", "string:b" },
    { "filter(1 to 3, function($x) { xs:untypedAtomic('true') })",
      "integer:1 integer:2 integer:3" },
    { "filter(1 to 3, function($x) { xs:untypedAtomic('0') })", "" },
    { "filter(1 to 3, function($x) { xs:untypedAtomic('yes') })",
      "error:FORG0001" },
    { "filter(1 to 3, function($x) { 'true' })", "error:XPTY0004" },
    { "filter(1 to 3, function($x) { 1 })", "error:XPTY0004" },
    { "filter(1 to 3, function($x) { () })", "error:XPTY0004" },
    { "filter(1 to 3, function($x) { (true(), true()) })",
      "error:XPTY0004" },
    { "filter(1 to 5, function($x) { if ($x = 3) then 'x' else true() })",
      "error:XPTY0004" },
    { "filter('a', upper-case#1)", "error:XPTY0004" },
    { "filter(1, function($x) { upper-case#1 })", "error:FOTY0013" },
    { "filter(1 to 3, function($x as xs:string) { true() })",
      "error:XPTY0004" },
    { "filter((), function($x) { 'true' })", "" },
    { "filter((), function($a, $b) { true() })", "error:XPTY0004" },
    { "filter((1, 0), function($x) { 1 idiv $x = 1 })[1]",
      "error:FOAR0001" },

    /* fn:fold-left and fn:fold-right (16.2.3, 16.2.4) */
    { "fold-left((1, 2, 3), 0, function($a, $b) { ($a, $b) })",
      "integer:0 integer:1 integer:2 integer:3" },
    { "fold-right((1, 2, 3), 0, function($a, $b) { ($a, $b) })",
      "integer:1 integer:2 integer:3 integer:0" },
    { "fold-left(('a', 'b', 'c'), '', function($acc, $s) { $acc || $s }), "
      "fold-right(('a', 'b', 'c'), '', function($s, $acc) "
      "{ $acc || $s })", "string:abc string:cba" },
    { "fold-left(1 to 5, (), function($acc, $x) { ($x, $acc) })",
      "integer:5 integer:4 integer:3 integer:2 integer:1" },
    { "fold-left((1, 2), 0, function($a as xs:integer, $b as xs:integer) "
      "as xs:integer { $a + $b })", "integer:3" },
    { "fold-left((), 'z', function($a, $b) { error() }), "
      "fold-right((), 'z', function($a, $b) { error() })",
      "string:z string:z" },
    { "fold-left((), 0, function($a) { 0 })", "error:XPTY0004" },
    { "fold-right((), 0, function($a) { 0 })", "error:XPTY0004" },
    { "fold-left(1 to 3, 0, function($a, $b, $c) { 0 })",
      "error:XPTY0004" },
    { "fold-left((), 0, 1)", "error:XPTY0004" },
    { "fold-left((1, 2), 0, function($a as xs:string, $b) { 1 })",
      "error:XPTY0004" },
    { "fold-right((1, 2), 0, function($a, $b as xs:string) { 1 })",
      "error:XPTY0004" },
    /* Loops, not recursion: far deeper than the depth limit */
    { "fold-left(1 to 1000000, 0, function($a, $b) { $a + 1 }), "
      "fold-right(1 to 1000000, 0, function($a, $b) { $b + 1 })",
      "integer:1000000 integer:1000000" },
    /* Errors in the order of the calls: from the end for fold-right */
    { "fold-left((0, 'a'), 0, function($acc, $x) { $acc + 1 idiv $x })",
      "error:FOAR0001" },
    { "fold-right((0, 'a'), 0, function($x, $acc) { 1 idiv $x + $acc })",
      "error:XPTY0004" },
    { "fold-right((1, 0), 0, function($x, $acc) { 1 idiv $x })",
      "error:FOAR0001" },

    /* fn:for-each-pair (16.2.5): up to the shorter sequence */
    { "for-each-pair((1, 2, 3), (4, 5), function($a, $b) { $a + $b })",
      "integer:5 integer:7" },
    { "for-each-pair((1, 2), (4, 5, 6), function($a, $b) { $a * $b })",
      "integer:4 integer:10" },
    { "for-each-pair(('a', 'b'), ('x', 'y'), concat#2)",
      "string:ax string:by" },
    { "for-each-pair(1 to 2, 1 to 2, function($a, $b) { ($a, $b) })",
      "integer:1 integer:1 integer:2 integer:2" },
    { "for-each-pair((1, 2), (), function($a, $b) { error() })", "" },
    { "for-each-pair((), (), function($a) { 1 })", "error:XPTY0004" },
    { "for-each-pair((), 1, ())", "error:XPTY0004" },
    { "for-each-pair((1, 2), (3, 'a'), function($a, $b) { $a + $b })",
      "error:XPTY0004" },
    { "for-each-pair((1, 0), (1, 1), function($a, $b) { $b idiv $a })[1]",
      "error:FOAR0001" },

    /* fn:sort (16.2.6), the examples of the spec, and stability */
    { "sort((1, 4, 6, 5, 3))",
      "integer:1 integer:3 integer:4 integer:5 integer:6" },
    { "sort((1, -2, 5, 10, -10, 10, 8), (), abs#1)",
      "integer:1 integer:-2 integer:5 integer:8 integer:10 integer:-10 "
      "integer:10" },
    { "sort(1 to 5, (), function($x) { $x mod 2 })",
      "integer:2 integer:4 integer:1 integer:3 integer:5" },
    { "sort((-0e0, 0e0, 0)), sort((0, -0e0, 0e0))",
      "double:-0 double:0 integer:0 integer:0 double:-0 double:0" },
    { "sort(()), sort((), (), function($x) { error() })", "" },
    { "sort(reverse(1 to 4)), sort(1 to 3)",
      "integer:1 integer:2 integer:3 integer:4 integer:1 integer:2 "
      "integer:3" },
    { "sort((3, 1, 2), (), function($x) { -$x })",
      "integer:3 integer:2 integer:1" },
    { "sort((1, 3, 2), (), function($x) as xs:string { string($x) }), "
      "sort((10, 9), (), string#1)",
      "integer:1 integer:2 integer:3 integer:10 integer:9" },
    { "sort((1, 3, 2), (), function($x as xs:string) { $x })",
      "error:XPTY0004" },
    /* Nodes, by their typed values or a key */
    { "sort(//x)", "e:x#x3 e:x#x1 e:x#x2" },
    { "sort(//x, (), function($e) { -number(substring($e/@id, 2)) })",
      "e:x#x3 e:x#x2 e:x#x1" },
    /* NaN first, the empty key before it */
    { "sort((1, xs:double('NaN'), 0))",
      "double:NaN integer:0 integer:1" },
    { "sort((xs:double('NaN'), 1, xs:float('NaN'), 0, "
      "xs:double('NaN')))",
      "double:NaN float:NaN double:NaN integer:0 integer:1" },
    { "sort(('a', xs:double('NaN'))), sort((xs:double('NaN'), 'a'))",
      "double:NaN string:a double:NaN string:a" },
    { "sort((1, 2), (), function($x) { if ($x = 1) then "
      "xs:double('NaN') else () })", "integer:2 integer:1" },
    { "sort((1, 2), (), function($x) { if ($x = 1) then () else "
      "xs:double('NaN') })", "integer:1 integer:2" },
    { "sort((1, 2, 3), (), function($x) { if ($x = 2) then () else if "
      "($x = 3) then xs:double('NaN') else 0 })",
      "integer:2 integer:3 integer:1" },
    { "sort(('a', 'b', 'c'), (), function($x) { if ($x = 'c') then "
      "xs:double('NaN') else $x })", "string:c string:a string:b" },
    /* Composite keys: position by position, a prefix first */
    { "sort(('a', 'b'), (), function($x) { if ($x = 'a') then (1, 2) "
      "else 1 })", "string:b string:a" },
    { "sort(('a', 'b', 'c'), (), function($x) { if ($x = 'a') then "
      "(1, 2) else if ($x = 'b') then (1, 1) else 1 })",
      "string:c string:b string:a" },
    { "sort((1, 2), (), function($x) { if ($x = 1) then "
      "(1, xs:double('NaN')) else (1, ()) })", "integer:2 integer:1" },
    { "sort(('a', 'b'), (), function($x) { if ($x = 'a') then (1, 'x') "
      "else (2, 2) })", "string:a string:b" },
    { "sort((2, 1), (), function($x) { ($x, 'a') }), "
      "sort(1, (), function($x) { (1, 'a') })",
      "integer:1 integer:2 integer:1" },
    { "sort(('a', 'b'), (), function($x) { if ($x = 'a') then (1, 'x') "
      "else (1, 2) })", "error:XPTY0004" },
    /* Strings, URIs and untyped values under the collation; untyped
     * values against numbers can't be compared */
    { "sort((xs:untypedAtomic('b'), 'a', xs:anyURI('c'), "
      "xs:untypedAtomic('A')))",
      "untypedAtomic:A string:a untypedAtomic:b anyURI:c" },
    { "sort((xs:untypedAtomic('10'), '9')), "
      "sort((xs:untypedAtomic('2'), xs:untypedAtomic('10')))",
      "untypedAtomic:10 string:9 untypedAtomic:10 untypedAtomic:2" },
    { "sort((xs:untypedAtomic('10'), 9))", "error:XPTY0004" },
    { "sort((1, xs:untypedAtomic('2')))", "error:XPTY0004" },
    { "sort((1, 'a'))", "error:XPTY0004" },
    { "sort(('b', 'A', 'a', 'B'), " HTML_ASCII ")",
      "string:A string:a string:b string:B" },
    { "sort(('b', 'A', 'a'), ()), sort(('b', 'A', 'a'), "
      "'http://www.w3.org/2005/xpath-functions/collation/codepoint')",
      "string:A string:a string:b string:A string:a string:b" },
    /* Types without order raise XPTY0004 when two keys meet, also when
     * they are equal, and nothing for one item */
    { "sort((xs:duration('P1Y'), xs:duration('P12M')))",
      "error:XPTY0004" },
    { "sort((xs:yearMonthDuration('P13M'), xs:yearMonthDuration('P1Y')))",
      "yearMonthDuration:P1Y yearMonthDuration:P1Y1M" },
    { "sort((xs:dayTimeDuration('PT1H'), xs:yearMonthDuration('P1M')))",
      "error:XPTY0004" },
    { "sort((xs:duration('P1Y'), 1))", "error:XPTY0004" },
    { "sort((xs:QName('a'), xs:QName('a')))", "error:XPTY0004" },
    { "sort((xs:gYear('2001'), xs:gYear('2000')))", "error:XPTY0004" },
    { "sort((xs:date('2000-01-01'), xs:dateTime('2000-01-01T00:00:00')))",
      "error:XPTY0004" },
    { "sort(xs:duration('P1Y')), sort(xs:QName('a'))",
      "duration:P1Y QName:a" },
    { "sort(('a', 'b'), (), function($x) { if ($x = 'a') then "
      "(1, xs:QName('q')) else (2, xs:QName('q')) })",
      "string:a string:b" },
    { "sort(('a', 'b'), (), function($x) { (1, xs:QName('q')) })",
      "error:XPTY0004" },
    { "sort((true(), false(), true()))",
      "boolean:false boolean:true boolean:true" },
    { "sort((xs:hexBinary('0F'), xs:hexBinary('0A')))",
      "hexBinary:0A hexBinary:0F" },
    /* Mixed decimals and doubles don't compare transitively: any order
     * will do, but every item is there */
    { "count(sort((1, 1e0, 1.0000000000000000000000001, xs:float(1), 2, "
      "0.5e0, 1.0000000000000000000000001, 1e0)))", "integer:8" },
    /* The spec over Saxon: an unknown collation is FOCH0002, also for
     * empty input, and a function as a key FOTY0013 */
    { "sort((1, 2), 'http://unknown/collation')", "error:FOCH0002" },
    { "sort((), 'http://unknown/collation', function($x) { $x })",
      "error:FOCH0002" },
    { "sort((1, 2), (), function($x) { upper-case#1 })",
      "error:FOTY0013" },
    { "sort(upper-case#1)", "error:FOTY0013" },
    /* The key function: its arity first, then called once per item,
     * also for a single item */
    { "sort((), (), function($x, $y) { 1 })", "error:XPTY0004" },
    { "sort((), (), 1)", "error:XPTY0004" },
    { "sort(1 to 3, (), ())", "error:XPTY0004" },
    { "sort(1, (), function($x) { error() })", "error:FOER0000" },
    { "sort(('b', 'a'), 5)", "error:XPTY0004" },

    /* Map constructors (3.11.1.1): keys are atomized, one atomic value
     * each, and a duplicate key is XQDY0137 */
    { "map {}", "map:0" },
    { "map { 1: 2 }", "map:1" },
    { "map { 'a': 1, 'b': (2, 3) }?b", "integer:2 integer:3" },
    { "map { 'a': 1, 'b': () }?b", "" },
    { "map:keys(map { @a: 1 }) instance of xs:untypedAtomic",
      "boolean:true" },
    { "map { (): 1 }", "error:XPTY0004" },
    { "map { (1, 2): 1 }", "error:XPTY0004" },
    { "map { map {}: 1 }", "error:FOTY0013" },
    { "map { upper-case#1: 1 }", "error:FOTY0013" },
    { "map { 1: 1, 1.0e0: 2 }", "error:XQDY0137" },
    { "map { 'a': 1, xs:untypedAtomic('a'): 2 }", "error:XQDY0137" },
    { "map { 'a': 1, xs:anyURI('a'): 2 }", "error:XQDY0137" },
    { "map { xs:dayTimeDuration('PT0S'): 1, "
      "xs:yearMonthDuration('P0M'): 2 }", "error:XQDY0137" },
    { "map { 0.1: 1, 0.1e0: 2 } => map:size()", "integer:2" },
    /* Each key, then its value, left to right; a duplicate is found
     * when the entry goes in */
    { "map { 1 div 0: 1, 1: 2 }", "error:FOAR0001" },
    { "map { 1: 1 div 0, 1: 2 }", "error:FOAR0001" },
    { "map { 1: 2, 1: 1 div 0 }", "error:FOAR0001" },
    { "map { 1: 2, 1: 3, 1 div 0: 4 }", "error:XQDY0137" },
    { "map { 'a': map { 'b': 5 } }?a?b", "integer:5" },

    /* op:same-key (F&O 3.1, 17.1.1): numbers by exact value, strings
     * by codepoints, dates and times with a timezone only against one
     * with a timezone, and no key of one group equals one of another */
    { "map:contains(map { 1: 0 }, 1.0), map:contains(map { 1: 0 }, 1e0), "
      "map:contains(map { 1: 0 }, xs:float('1')), "
      "map:contains(map { 1.5: 0 }, xs:float('1.5')), "
      "map:contains(map { 0.1: 0 }, 0.1e0), "
      "map:contains(map { 0.1e0: 0 }, xs:float('0.1'))",
      "boolean:true boolean:true boolean:true boolean:true boolean:false "
      "boolean:false" },
    { "map:contains(map { xs:decimal('0.1000000000000000055511151231257827"
      "021181583404541015625'): 0 }, 0.1e0), "
      "map:contains(map { 1.0000000000000000000000000001: 0 }, 1e0), "
      "map:contains(map { 9007199254740993: 0 }, 9007199254740992e0), "
      "map:contains(map { 9007199254740992: 0 }, 9007199254740992e0), "
      "map:contains(map { 1e20: 0 }, 100000000000000000000)",
      "boolean:true boolean:false boolean:false boolean:true boolean:true" },
    { "map:contains(map { 0: 0 }, -0.0e0), "
      "map:contains(map { xs:float('-0'): 0 }, 0), "
      "map:contains(map { xs:double('INF'): 0 }, xs:float('INF')), "
      "map:contains(map { xs:double('INF'): 0 }, xs:double('-INF')), "
      "map:contains(map { xs:double('NaN'): 0 }, xs:float('NaN'))",
      "boolean:true boolean:true boolean:true boolean:false boolean:true" },
    { "map:contains(map { 'a': 0 }, xs:anyURI('a')), "
      "map:contains(map { xs:anyURI('a'): 0 }, xs:untypedAtomic('a')), "
      "map:contains(map { 'a': 0 }, xs:NCName('a')), "
      "map:contains(map { 'a': 0 }, 'A'), "
      "map:contains(map { '1': 0 }, 1), "
      "map:contains(map { true(): 0 }, 1), "
      "map:contains(map { QName('', 'b'): 0 }, 'b')",
      "boolean:true boolean:true boolean:true boolean:false boolean:false "
      "boolean:false boolean:false" },
    { "map:contains(map { xs:date('2020-01-01'): 0 }, "
      "xs:date('2020-01-01Z')), "
      "map:contains(map { xs:date('2020-01-01Z'): 0 }, "
      "xs:date('2020-01-01+00:00')), "
      "map:contains(map { xs:dateTime('2020-01-01T12:00:00Z'): 0 }, "
      "xs:dateTime('2020-01-02T02:00:00+14:00')), "
      "map:contains(map { xs:date('2020-01-01'): 0 }, "
      "xs:dateTime('2020-01-01T00:00:00')), "
      "map:contains(map { xs:time('24:00:00'): 0 }, xs:time('00:00:00')), "
      "map:contains(map { xs:time('05:00:00+05:00'): 0 }, "
      "xs:time('00:00:00Z'))",
      "boolean:false boolean:true boolean:true boolean:false boolean:true "
      "boolean:true" },
    { "map:contains(map { xs:duration('P1D'): 0 }, "
      "xs:dayTimeDuration('PT24H')), "
      "map:contains(map { xs:duration('P1M'): 0 }, "
      "xs:dayTimeDuration('P30D')), "
      "map:contains(map { xs:duration('P1Y'): 0 }, "
      "xs:yearMonthDuration('P12M')), "
      "map:contains(map { xs:hexBinary('41'): 0 }, "
      "xs:base64Binary('QQ==')), "
      "map:contains(map { xs:hexBinary('4a'): 0 }, xs:hexBinary('4A')), "
      "map:contains(map { QName('urn:x', 'a:b'): 0 }, "
      "QName('urn:x', 'c:b'))",
      "boolean:true boolean:false boolean:true boolean:false boolean:true "
      "boolean:true" },
    /* The spec over Saxon: with different timezones, the instants of
     * dates, gYears, gDays and times differ, and xs:time isn't reduced
     * modulo 24 hours (F&O 3.1, 9.4.4, 9.4.7, 9.4.11 and 9.4.14) */
    { "map:size(map:merge((map { xs:date('2020-01-01-01:00'): 1 }, "
      "map { xs:date('2020-01-01Z'): 2 })))", "integer:2" },
    { "map:contains(map { xs:gYear('2020-12:00'): 0 }, "
      "xs:gYear('2020+12:00')), "
      "map:contains(map { xs:gDay('---01-01:00'): 0 }, xs:gDay('---01Z')), "
      "map:contains(map { xs:time('08:00:00+09:00'): 0 }, "
      "xs:time('17:00:00-06:00')), "
      "map:size(map { xs:time('23:00:00-01:00'): 1, "
      "xs:time('00:00:00Z'): 2 })",
      "boolean:false boolean:false boolean:false integer:2" },
    /* Keys equal across types hash equal */
    { "let $m := map:merge(for $i in 1 to 2000 return map { $i: $i }) "
      "return every $i in 1 to 2000 satisfies "
      "$m(xs:double($i)) = $i and $m(xs:float($i)) = $i and "
      "$m(xs:decimal($i)) = $i and $m(xs:unsignedShort($i)) = $i",
      "boolean:true" },
    { "let $m := map:merge(for $i in 1 to 500 return map { $i div 4: $i }) "
      "return every $i in 1 to 500 satisfies "
      "$m(xs:double($i) div 4) = $i and $m(xs:float($i) div 4) = $i",
      "boolean:true" },
    { "let $m := map:merge(for $i in 1 to 500 return "
      "map { xs:dateTime('2020-01-01T00:00:00Z') + "
      "xs:dayTimeDuration('PT1H') * $i: $i }) "
      "return every $i in 1 to 500 satisfies "
      "$m(adjust-dateTime-to-timezone(xs:dateTime('2020-01-01T00:00:00Z') "
      "+ xs:dayTimeDuration('PT1H') * $i, xs:dayTimeDuration('PT5H'))) "
      "= $i", "boolean:true" },
    { "let $m := map:merge(for $i in 1 to 500 return "
      "map { string($i): $i }) "
      "return every $i in 1 to 500 satisfies "
      "$m(xs:anyURI(string($i))) = $i and "
      "$m(xs:untypedAtomic(string($i))) = $i and empty($m($i))",
      "boolean:true" },
    { "map { xs:duration('P1Y1D'): 1 }(xs:duration('P12MT24H')), "
      "map { 1e400: 2 }(xs:float('INF'))", "integer:1 integer:2" },
    /* The order of keys is fixed, the same for map:keys, ?* and
     * map:for-each */
    { "map:keys(map { 'c': 1, 'a': 2, 'b': 3 })",
      "string:c string:a string:b" },
    { "map { 'c': 1, 'a': 2, 'b': 3 }?*", "integer:1 integer:2 integer:3" },
    { "map:for-each(map { 'c': 1, 'a': 2, 'b': 3 }, "
      "function($k, $v) { $k })", "string:c string:a string:b" },
    { "map:keys(map { 1.0: 0, 1.5e0: 1, xs:float('2.5'): 2, 3: 3, "
      "'x': 4 })",
      "string:x integer:3 decimal:1 double:1.5 float:2.5" },

    /* A map called as a function (3.11.1.2): the argument is converted
     * to one atomic value, and xs:untypedAtomic stays untyped */
    { "map { 1: 2 }(1), map { 1: 2 }(1.0e0), map { 1: 2 }(2)",
      "integer:2 integer:2" },
    { "map { '1': 2 }(@a), map { 1: 2 }(@a)", "integer:2" },
    { "map { 1: 2 }(())", "error:XPTY0004" },
    { "map { 1: 2 }((1, 2))", "error:XPTY0004" },
    { "map { 1: 2 }(map {})", "error:FOTY0013" },
    { "map { 1: 2 }(1, 2)", "error:XPTY0004" },
    { "let $m := map { 1: 2 } return $m(?)(1)", "integer:2" },
    /* The spec over Saxon: a partial application of a map is a
     * function item, not a map (3.1.5.1) */
    { "map { 1: 2 }(?) instance of map(*), "
      "map { 1: 2 }(?) instance of function(xs:anyAtomicType) as item()*",
      "boolean:false boolean:true" },
    { "function-name(map {}), function-arity(map {}), "
      "function-arity(map { 1: 2 }(?))", "integer:1 integer:1" },

    /* Lookups (3.11.3): in the order of the maps, then of the keys */
    { "map { 'a': 1 }?a, map { 1: 'x' }?1, map { '1': 'x' }?1, "
      "map { 1.0: 'y' }?1", "integer:1 string:x string:y" },
    { "map { 'a': 1 }?b", "" },
    { "(map { 'a': 1, 'b': 2 }, map { 'a': 3 })?a", "integer:1 integer:3" },
    { "(map { 1: 'a', 2: 'b' }, map { 1: 'c' })?(2, 1)",
      "string:b string:a string:c" },
    { "sort(map { 1: (1, 2), 2: 3 }?*)", "integer:1 integer:2 integer:3" },
    { "(map { 1: 2 }, map { 3: 4 })?*", "integer:2 integer:4" },
    { "map { 1: 2 }?99999999999999999999", "" },
    { "map { 1: 2 }?(@a), map { '1': 3 }?(@a)", "integer:3" },
    { "map { 1: 2 }?(map {})", "error:FOTY0013" },
    { "(1)?*", "error:XPTY0004" },
    { "(1)?a", "error:XPTY0004" },
    { "(map { 1: 2 }, 1)?1", "error:XPTY0004" },
    { "(upper-case#1)?1", "error:XPTY0004" },
    /* The key expression is evaluated once, and only for a map */
    { "()?a, ()?(error())", "" },
    { "map { 1: 2 }?(error())", "error:FOER0000" },
    { "(map { 1: 2 }, map { 1: 3 })?(1, 1)",
      "integer:2 integer:2 integer:3 integer:3" },
    /* Unary lookups apply to the context item */
    { "map { 'a': 1, 'b': 2 }[?a = 1] ! ?b", "integer:2" },
    { "(map { 'a': 1 }, map { 'a': 2 })[?a = 2]?a", "integer:2" },
    { "(map { 1: 'a', 2: 'b' }) ! ?*", "string:b string:a" },
    { "?a", "error:XPTY0004" },
    { "function() { ?a }()", "error:XPDY0002" },

    /* Map tests (2.5.5.8): matching, never conversion */
    { "map {} instance of map(*), "
      "map {} instance of map(xs:integer, xs:string), "
      "map { 1: 'a' } instance of map(xs:integer, xs:string), "
      "map { 1: 'a' } instance of map(xs:string, item()*)",
      "boolean:true boolean:true boolean:true boolean:false" },
    { "map { 1: (1, 2) } instance of map(xs:integer, xs:integer), "
      "map { 1: (1, 2) } instance of map(xs:integer, xs:integer+), "
      "map { 1: @a } instance of map(xs:integer, xs:integer), "
      "map { 1: @a } instance of map(xs:integer, attribute())",
      "boolean:false boolean:true boolean:false boolean:true" },
    { "map { 1: map { 2: 3 } } instance of "
      "map(xs:integer, map(xs:integer, xs:integer)), "
      "map { 1: map { 2: 'x' } } instance of "
      "map(xs:integer, map(xs:integer, xs:integer))",
      "boolean:true boolean:false" },
    { "map {} instance of function(*), map {} instance of item(), "
      "upper-case#1 instance of map(*), 1 instance of map(*)",
      "boolean:true boolean:true boolean:false boolean:false" },
    { "function($m as map(xs:integer, xs:integer)) { 1 }(map { 1: @a })",
      "error:XPTY0004" },
    { "function() as map(*) { map { 1: 2 } }()", "map:1" },
    { "map { 1: 2 } treat as map(xs:string, item()*)", "error:XPDY0050" },
    { "map { 1: 2 } treat as map(xs:integer, item()*)", "map:1" },
    { "map {} instance of map(node(), item())", "error:XPST0003" },
    { "map {} instance of map(xs:anyType, item())", "error:XPST0051" },
    /* Against a typed function test (2.5.5.7): arity 1, a parameter of
     * exactly one atomic value, a result that allows () */
    { "map { 1: 'a' } instance of function(xs:anyAtomicType) as item()*, "
      "map { 1: 'a' } instance of function(xs:integer) as xs:string?, "
      "map { 1: 'a' } instance of function(xs:integer) as xs:string, "
      "map { 1: 'a' } instance of function(xs:integer?) as item()*",
      "boolean:true boolean:true boolean:false boolean:false" },
    { "map { 1: 'a' } instance of function(item()) as item()*, "
      "map { 1: 'a' } instance of "
      "function(xs:integer, xs:integer) as item()*, "
      "map { 1: 'a' } instance of function(xs:integer) as xs:integer?, "
      "map {} instance of function(xs:string) as empty-sequence()",
      "boolean:false boolean:false boolean:false boolean:true" },
    /* Function coercion (3.1.5.3) wraps the map, which is then no
     * longer a map */
    { "function($f as function(xs:anyAtomicType) as item()*) "
      "{ $f instance of map(*) }(map { 1: 'a' })", "boolean:false" },
    { "function($f as function(xs:integer) as xs:string?) "
      "{ $f(1), $f(2) }(map { 1: 'a' })", "string:a" },
    { "function($f as function(xs:integer) as xs:integer?) "
      "{ $f(1) }(map { 1: 'a' })", "error:XPTY0004" },
    { "function($m as map(*)) { $m?1 }(map { 1: 'a' })", "string:a" },

    /* Maps in the higher-order functions */
    { "for-each((1, 2, 3), map { 1: 'a', 2: 'b' })", "string:a string:b" },
    { "filter((1, 2, 3), map { 1: true(), 2: false(), 3: true() })",
      "integer:1 integer:3" },
    { "sort((1, 2, 3), (), map { 1: 3, 2: 1, 3: 2 })",
      "integer:2 integer:3 integer:1" },
    { "fold-left((1, 2), 0, map {})", "error:XPTY0004" },
    { "for-each-pair(1, 2, map {})", "error:XPTY0004" },
    { "map:for-each(map {}, map {})", "error:XPTY0004" },
    { "map:for-each(map {}, function($k) { $k })", "error:XPTY0004" },
    { "map:for-each(map {}, function($k, $v) { $k })", "" },
    { "sort(map:for-each(map { 1: 2, 3: 4 }, function($k, $v) "
      "{ $k + $v }))", "integer:3 integer:7" },

    /* The map functions (F&O 3.1, 17.1) */
    { "map:size(map {}), map:size(map { 1: 2, 'a': (3, 4) })",
      "integer:0 integer:2" },
    { "map:keys(map {})", "" },
    { "map:get(map { 1: 'a' }, 1.0e0), map:get(map { 1: 'a' }, 2), "
      "map:contains(map { 1: () }, 1), map:contains(map { 1: () }, 2)",
      "string:a boolean:true boolean:false" },
    { "map:get((), 1)", "error:XPTY0004" },
    { "map:get(map {}, ())", "error:XPTY0004" },
    { "map:get(1, 1)", "error:XPTY0004" },
    { "map:put(map { 1: 'a' }, 1.0, 'b') ! (map:keys(.), ?1)",
      "decimal:1 string:b" },
    { "map:put(map { 1: 'a' }, 2, ('b', 'c'))?2", "string:b string:c" },
    { "let $m := map { 1: 'a' }, $n := map:put($m, 2, 'b') "
      "return (map:size($m), map:size($n), $m?2)", "integer:1 integer:2" },
    { "map:entry('a', (1, 2))?a", "integer:1 integer:2" },
    { "map:entry((), 1)", "error:XPTY0004" },
    { "map:entry(map {}, 1)", "error:FOTY0013" },
    { "map:size(map:remove(map { 1: 'a', 2: 'b' }, "
      "(1.0e0, 'x', xs:float('2'))))", "integer:0" },
    { "map:keys(map:remove(map { 1: 2, 3: 4 }, (@a, 3)))", "integer:1" },
    { "let $m := map { 1: 2 } "
      "return (map:size(map:remove($m, 1)), map:size($m))",
      "integer:0 integer:1" },
    { "map:size(map:remove(map { 1: 2 }, ()))", "integer:1" },
    /* map:merge (17.1.2) and its duplicates option (1.5) */
    { "map:merge(()), map:merge((map { 1: 'a' }, map { 2: 'b' }))",
      "map:0 map:2" },
    { "map:merge((map { 1: 'a' }, map { 1.0: 'b' })) "
      "! (map:keys(.) instance of xs:integer, ?1)",
      "boolean:true string:a" },
    { "map:merge((map { 1: 'a' }, map { 1.0: 'b' }), "
      "map { 'duplicates': 'use-first' }) "
      "! (map:keys(.) instance of xs:integer, ?1)",
      "boolean:true string:a" },
    { "map:merge((map { 1: 'a' }, map { 1.0: 'b' }, map { 1e0: 'c' }), "
      "map { 'duplicates': 'use-any' }) "
      "! (map:keys(.) instance of xs:integer, ?1)",
      "boolean:true string:a" },
    { "map:merge((map { 1: 'a' }, map { 1.0: 'b' }), "
      "map { 'duplicates': 'use-last' }) "
      "! (map:keys(.) instance of xs:decimal, ?1)",
      "boolean:true string:b" },
    { "map:merge((map { 1: 'a' }, map { 1.0: 'b' }), "
      "map { 'duplicates': 'combine' }) "
      "! (map:keys(.) instance of xs:decimal, ?1)",
      "boolean:true string:a string:b" },
    { "map:merge((map { 1: (1, 2) }, map { 1: () }, map { 1: 3 }, "
      "map { 2: 4 }), map { 'duplicates': 'combine' }) ! (?1, ?2)",
      "integer:1 integer:2 integer:3 integer:4" },
    { "map:merge((map { 1: 'a' }, map { 2: 'b' }), "
      "map { 'duplicates': 'reject' }) => map:size()", "integer:2" },
    { "map:merge((map { 1: 'a' }, map { 1: 'b' }), "
      "map { 'duplicates': 'reject' })", "error:FOJS0003" },
    { "map:merge((map { 1: 'a' }, map { 1: 'b' }), "
      "map { 'duplicates': xs:untypedAtomic('use-last') })?1, "
      "map:merge((map { 1: 'a' }, map { 1: 'b' }), "
      "map { 'duplicates': xs:anyURI('use-last') })?1, "
      "map:merge((map { 1: 'a' }, map { 1: 'b' }), "
      "map { 'duplicates': xs:token('use-last') })?1, "
      "map:merge((map { 1: 'a' }, map { 1: 'b' }), "
      "map { xs:untypedAtomic('duplicates'): 'use-last' })?1",
      "string:b string:b string:b string:b" },
    { "map:merge((map { 1: 'a' }, map { 1: 'b' }), "
      "map { 'foo': 'bar', QName('urn:x', 'duplicates'): 'reject' })?1",
      "string:a" },
    { "map:merge((), map { 'duplicates': 'bogus' })", "error:FOJS0005" },
    { "map:merge((map { 1: 'a' }, map { 1: 'b' }), "
      "map { 'duplicates': 'USE-LAST' })", "error:FOJS0005" },
    { "map:merge((map { 1: 'a' }, map { 1: 'b' }), "
      "map { 'duplicates': ' use-last ' })", "error:FOJS0005" },
    { "map:merge((), map { 'duplicates': 1 })", "error:XPTY0004" },
    { "map:merge((), map { 'duplicates': () })", "error:XPTY0004" },
    { "map:merge((), map { 'duplicates': ('use-first', 'use-last') })",
      "error:XPTY0004" },
    { "map:merge((map {}, 1))", "error:XPTY0004" },
    { "map:merge(map { 1: 2 }, ())", "error:XPTY0004" },
    { "map:merge(map { 1: 2 }, map {}) instance of "
      "map(xs:integer, xs:integer)", "boolean:true" },

    /* deep-equal (F&O 3.1, 14.2.3): keys by op:same-key, values under
     * the collation */
    { "deep-equal(map {}, map {}), "
      "deep-equal(map { 1: 'a' }, map { 1.0e0: 'a' }), "
      "deep-equal(map { 1: 'a' }, map { 1: 'A' }), "
      "deep-equal(map { 1: 'a' }, map { '1': 'a' }), "
      "deep-equal(map { 1: 2 }, map { 1: 2, 3: 4 })",
      "boolean:true boolean:true boolean:false boolean:false "
      "boolean:false" },
    { "deep-equal(map { 1: 'a' }, map { 1: 'A' }, " HTML_ASCII "), "
      "deep-equal(map { 'a': 1 }, map { 'A': 1 }, " HTML_ASCII ")",
      "boolean:true boolean:false" },
    { "deep-equal(map { 1: (1, 2) }, map { 1: (2, 1) }), "
      "deep-equal(map { 1: x[1] }, map { 1: x[1] }), "
      "deep-equal((map {}, 1), (map {}, 2)), deep-equal(map {}, 1), "
      "deep-equal(map { 1: map { 2: 3 } }, map { 1: map { 2: 3 } })",
      "boolean:false boolean:true boolean:false boolean:false "
      "boolean:true" },
    /* The spec over Saxon: a function item that is not a map is
     * FOTY0015, also against a map, but only once it is compared */
    { "deep-equal(map {}, upper-case#1)", "error:FOTY0015" },
    { "deep-equal(upper-case#1, map {})", "error:FOTY0015" },
    { "deep-equal(map { 1: upper-case#1 }, map { 2: 1 })",
      "boolean:false" },
    { "deep-equal(map { 1: upper-case#1 }, map { 1: 1 })",
      "error:FOTY0015" },

    /* Operations that reject a map */
    { "data(map {})", "error:FOTY0013" },
    { "map {} + 1", "error:FOTY0013" },
    { "map {} = 1", "error:FOTY0013" },
    { "map { 1: 2 } eq map { 1: 2 }", "error:FOTY0013" },
    { "string(map {})", "error:FOTY0014" },
    { "boolean(map {})", "error:FORG0006" },
    { "if (map {}) then 1 else 2", "error:FORG0006" },
    { "boolean((x[1], map {}))", "boolean:true" },
    { "map {} is x[1]", "error:XPTY0004" },
    { "map {} | x", "error:XPTY0004" },
    { "map {}/x", "error:XPTY0019" },
    { "x[1]/map { 1: 2 }", "map:1" },
    { "not(map {})", "error:FORG0006" },
    { "map {} || 'a'", "error:FOTY0013" },
    { "xs:string(map {})", "error:FOTY0013" },
    { "distinct-values(map {})", "error:FOTY0013" },
    { "sort(map {})", "error:FOTY0013" },
    { "index-of(map {}, 1)", "error:FOTY0013" },
    { "sum(map {})", "error:FOTY0013" },
    { "string-join(map {})", "error:FOTY0013" },
    { "map:remove(map { 1: 2 }, map {})", "error:FOTY0013" },
    { "count((map {}, map {}))", "integer:2" },

    /* More rows of the research tables */
    { "filter((1, 2, 3), map { 1: true(), 3: true() })", "error:XPTY0004" },
    { "filter((1, 2), map { 1: 'true', 2: true() })", "error:XPTY0004" },
    { "map:for-each(map { 1: 2 }, function($k as xs:string, $v) { $k })",
      "error:XPTY0004" },
    { "map:for-each(map { 1: 2 }, function($k, $v as xs:string) { $k })",
      "error:XPTY0004" },
    { "map:for-each(map { 1: 2 }, ())", "error:XPTY0004" },
    { "map:size(()), map:size((map {}, map {}))", "error:XPTY0004" },
    { "map:keys(())", "error:XPTY0004" },
    { "map:put(map {}, (), 1)", "error:XPTY0004" },
    { "map:put((), 1, 1)", "error:XPTY0004" },
    { "map:contains(map { 1: 2 }, (1, 2))", "error:XPTY0004" },
    { "function($f as function(xs:integer) as xs:string) "
      "{ function-name($f), function-arity($f) }(map { 1: 'a' })",
      "integer:1" },
    { "function($f as function(xs:integer) as xs:string) "
      "{ $f(2) }(map { 1: 'a' })", "error:XPTY0004" },
    { "function($f as function(xs:integer) as xs:string) "
      "{ $f('x') }(map { 1: 'a' })", "error:XPTY0004" },
    { "function($f as function(xs:integer, xs:integer) as xs:string) "
      "{ 1 }(map { 1: 'a' })", "error:XPTY0004" },
    { "function($m as map(xs:integer, xs:string)) { $m }(map { 1: 2 })",
      "error:XPTY0004" },
    { "map { xs:int(1): 'a' } instance of map(xs:integer, xs:string), "
      "map { 1: 'a' } instance of map(xs:int, xs:string), "
      "map { 1: 'a', 1.5: 'b' } instance of map(xs:numeric, xs:string), "
      "map {} instance of map(xs:error, item()*), "
      "map { 1: 'a' } instance of map(xs:error, item()*)",
      "boolean:true boolean:false boolean:true boolean:true boolean:false" },
    { "map { 1: 'a' } instance of map(xs:untypedAtomic, item()*), "
      "map { xs:untypedAtomic('a'): 1 } instance of "
      "map(xs:string, xs:integer), "
      "map { 1: 'a' } instance of map(xs:QName, item()*), "
      "map {} instance of array(*), "
      "map {} instance of function(xs:integer) as item()*",
      "boolean:false boolean:false boolean:false boolean:false "
      "boolean:true" },
    { "map {} instance of map(xs:NMTOKENS, item()*)", "error:XPST0051" },
    { "map {} instance of map(xs:anySimpleType, item()*)",
      "error:XPST0051" },
    { "1 treat as map(*)", "error:XPDY0050" },
    { "map {} treat as map(xs:string, xs:integer)", "map:0" },
    { "deep-equal(map { xs:double('NaN'): 1 }, map { xs:float('NaN'): 1 }), "
      "deep-equal(map { 1: xs:double('NaN') }, map { 1: xs:double('NaN') }), "
      "deep-equal(map { xs:date('2020-01-01'): 1 }, "
      "map { xs:date('2020-01-01Z'): 1 })",
      "boolean:true boolean:true boolean:false" },

    /* Array constructors (XPath 3.1, 3.11.2.1): a square one has a
     * member per expression, a curly one a member per item */
    { "[], array {}, [()], array { () }", "[] [] [()] []" },
    { "[(), (27, 17, 0)], array { (), (27, 17, 0) }",
      "[(), (integer:27 integer:17 integer:0)] "
      "[integer:27, integer:17, integer:0]" },
    { "array:size([(), (27, 17, 0)]), array:size(array { (), (27, 17, 0) })",
      "integer:2 integer:3" },
    { "[1, (2, 3), [4], map {}]",
      "[integer:1, (integer:2 integer:3), [integer:4], map:0]" },
    { "array { 1 to 3 }, array { x ! string(@id) }",
      "[integer:1, integer:2, integer:3] "
      "[string:x1, string:x2]" },
    { "count([]), count([1, 2]), [1, 2] instance of array(*)",
      "integer:1 integer:1 boolean:true" },
    /* Node identity is kept */
    { "[x[1]](1) is x[1], array { x }(2) is x[2]",
      "boolean:true boolean:true" },
    { "[1, 2, 3][2]", "" },
    { "[1, 2, 3][1]", "[integer:1, integer:2, integer:3]" },

    /* An array called as a function (3.11.2.2): array:get, with the
     * position converted to xs:integer by the function conversion
     * rules */
    { "[1, 2](2), [[1, 2, 3], [4, 5, 6]](2)(2), ['a', ('b', 'c')](2)",
      "integer:2 integer:5 string:b string:c" },
    { "[1, 2](@a), [1, 2](xs:untypedAtomic('2')), [1, 2]([2]), "
      "[1, 2](xs:byte(1))", "integer:1 integer:2 integer:2 integer:1" },
    { "[1, 2](xs:untypedAtomic('x'))", "error:FORG0001" },
    { "[1, 2](xs:untypedAtomic('1.0'))", "error:FORG0001" },
    { "[1, 2](1.0)", "error:XPTY0004" },
    { "[1, 2](1e0)", "error:XPTY0004" },
    { "[1, 2]('1')", "error:XPTY0004" },
    { "[1, 2](())", "error:XPTY0004" },
    { "[1, 2]((1, 2))", "error:XPTY0004" },
    { "[1, 2]([1, 2])", "error:XPTY0004" },
    { "[1, 2](map {})", "error:FOTY0013" },
    { "[1, 2](3)", "error:FOAY0001" },
    { "[1, 2](0)", "error:FOAY0001" },
    { "[1, 2](-1)", "error:FOAY0001" },
    { "[](1)", "error:FOAY0001" },
    { "[1, 2](99999999999999999999)", "error:FOAY0001" },
    { "[1, 2](-99999999999999999999)", "error:FOAY0001" },
    { "[1, 2]()", "error:XPTY0004" },
    { "[1, 2](1, 2)", "error:XPTY0004" },
    { "let $a := [10, 20] return ($a(?)(2), [10, 20] => array:get(1))",
      "integer:20 integer:10" },
    /* A partial application of an array is a function item, not an
     * array (3.1.5.1) */
    { "[1](?) instance of array(*), "
      "[1](?) instance of function(xs:integer) as item()*",
      "boolean:false boolean:true" },
    { "function-name([1]), function-arity([1]), function-arity([1](?))",
      "integer:1 integer:1" },

    /* Lookups in arrays (3.11.3): positions only, in the order of the
     * positions; ?* concatenates the members, one level deep */
    { "[1, 2, 3]?2, [1, 2, 3]?(3, 1), [[1, 2], [3]]?*?1, [1, [2, 3]]?*",
      "integer:2 integer:3 integer:1 integer:1 integer:3 "
      "integer:1 [integer:2, integer:3]" },
    { "[(1, 2), (), 3]?*", "integer:1 integer:2 integer:3" },
    { "[]?*, [1, 2]?(())", "" },
    { "[1, 2]?a", "error:XPTY0004" },
    { "[1, 2]?3", "error:FOAY0001" },
    { "[1, 2]?0", "error:FOAY0001" },
    { "[1, 2]?99999999999999999999", "error:FOAY0001" },
    { "[1, 2]?(1.0)", "error:XPTY0004" },
    { "[1, 2]?('1')", "error:XPTY0004" },
    { "[1, 2]?(@a), [1, 2]?(xs:untypedAtomic('2'))", "integer:1 integer:2" },
    { "[1, 2]?(xs:untypedAtomic('a'))", "error:FORG0001" },
    { "[1, 2, 3]?([2, [3]])", "integer:2 integer:3" },
    { "[1, 2]?(map {})", "error:FOTY0013" },
    { "[1, 2]?(upper-case#1)", "error:FOTY0013" },
    /* Maps and arrays on the left, in input order; a key wrong for one
     * of them fails the whole lookup */
    { "(map { 1: 'm' }, [10, 20], map { 2: 'n' })?1",
      "string:m integer:10" },
    { "([10, 20], map { 1: 'm' })?*", "integer:10 integer:20 string:m" },
    { "(map { 'a': 1 }, [1])?a", "error:XPTY0004" },
    { "([1], 2)?1", "error:XPTY0004" },
    /* The key is evaluated once, and only if there is an array */
    { "()?(error())", "" },
    { "([1, 2], [3, 4])?(trace(2, 'k'))", "integer:2 integer:4" },
    { "[[1, 2], [3, 4]] ! ?2 ! ?1", "integer:3" },

    /* Array tests (2.5.5.9): matching, never conversion */
    { "[1, 2] instance of array(xs:integer), "
      "[1, 'a'] instance of array(xs:integer), "
      "[(1, 2)] instance of array(xs:integer), "
      "[(1, 2)] instance of array(xs:integer+), "
      "[()] instance of array(xs:integer?)",
      "boolean:true boolean:false boolean:false boolean:true boolean:true" },
    { "[] instance of array(xs:error), "
      "[] instance of array(empty-sequence()), "
      "[1] instance of array(xs:error), "
      "[()] instance of array(empty-sequence())",
      "boolean:true boolean:true boolean:false boolean:true" },
    { "[xs:untypedAtomic('1')] instance of array(xs:integer), "
      "[@a] instance of array(xs:integer), "
      "[@a] instance of array(attribute()), [x[1]] instance of "
      "array(element(x))",
      "boolean:false boolean:false boolean:true boolean:true" },
    { "[[1]] instance of array(array(xs:integer)), "
      "[[1]] instance of array(array(xs:string)), "
      "[map { 1: 2 }] instance of array(map(xs:integer, xs:integer)), "
      "[1] instance of map(*), map {} instance of array(*), "
      "[1] instance of function(*), [1] instance of item()",
      "boolean:true boolean:false boolean:true boolean:false "
      "boolean:false boolean:true boolean:true" },
    { "1 treat as array(*)", "error:XPDY0050" },
    { "[1] treat as array(xs:string)", "error:XPDY0050" },
    { "[1] treat as array(xs:integer)", "[integer:1]" },
    { "function($a as array(xs:integer)) { $a }([xs:untypedAtomic('1')])",
      "error:XPTY0004" },
    { "function($a as array(xs:integer)) { array:size($a) }([1, 2])",
      "integer:2" },
    { "function() as array(xs:string) { ['a', 1] }()", "error:XPTY0004" },

    /* Against a typed function test (2.5.5.7): arity 1, a parameter of
     * a subtype of xs:integer, and every member an instance of the
     * result type, which need not allow () */
    { "[1] instance of function(xs:integer) as xs:integer, "
      "[()] instance of function(xs:integer) as xs:integer, "
      "[1] instance of function(xs:int) as xs:integer, "
      "[1] instance of function(xs:decimal) as xs:integer, "
      "[1] instance of function(xs:integer?) as xs:integer, "
      "[1] instance of function(xs:integer, xs:integer) as item()*, "
      "[] instance of function(xs:integer) as xs:error",
      "boolean:true boolean:false boolean:true boolean:false "
      "boolean:false boolean:false boolean:true" },
    { "[1] instance of function(xs:anyAtomicType) as item()*, "
      "[1] instance of function(item()) as item()*, "
      "[1, 'a'] instance of function(xs:integer) as xs:anyAtomicType",
      "boolean:false boolean:false boolean:true" },

    /* Function coercion (3.1.5.3) wraps the array, which is then no
     * longer an array; the members are checked by each call, never by
     * the coercion (D91) */
    { "function($f as function(xs:integer) as xs:string) "
      "{ $f instance of array(*), $f(1) }(['a', 2])",
      "boolean:false string:a" },
    { "function($f as function(xs:integer) as xs:string) "
      "{ $f(2) }(['a', 2])", "error:XPTY0004" },
    { "function($f as function(xs:integer) as item()*) "
      "{ $f(xs:untypedAtomic('2')) }([1, 2])", "integer:2" },
    { "function($f as function(xs:decimal) as item()*) "
      "{ $f(1) }([1, 2])", "integer:1" },
    { "function($f as function(xs:decimal) as item()*) "
      "{ $f(1.5) }([1, 2])", "error:XPTY0004" },
    { "function($f as function(xs:integer, xs:integer) as item()*) "
      "{ 1 }([1])", "error:XPTY0004" },
    { "function($f as function(xs:integer) as item()*) "
      "{ function-name($f), function-arity($f) }([1])", "integer:1" },
    /* The spec over Saxon: the coerced item is not an array */
    { "array:size(function($f as function(xs:integer) as item()*) "
      "{ $f }([1, 2]))", "error:XPTY0004" },

    /* Arrays as the functions of the higher-order functions (D80) */
    { "for-each((2, 1), [10, 20]), filter((1, 2), [true(), false()]), "
      "sort((1, 2), (), [20, 10])",
      "integer:20 integer:10 integer:1 integer:2 integer:1" },
    { "filter((1, 2), [true(), 'x'])", "error:XPTY0004" },
    { "array:for-each([2, 1], ['a', 'b']), "
      "array:filter([1, 2], [false(), true()]), "
      "array:sort([1, 2], (), [2, 1])",
      "[string:b, string:a] [integer:2] [integer:2, integer:1]" },
    { "fold-left((1, 2), 0, [1])", "error:XPTY0004" },
    { "fold-left((), 0, [1])", "error:XPTY0004" },
    { "for-each-pair((1), (2), [1])", "error:XPTY0004" },
    { "map:for-each(map {}, [1])", "error:XPTY0004" },
    { "array:fold-left([], 0, [1])", "error:XPTY0004" },
    { "array:fold-right([], 0, [1])", "error:XPTY0004" },
    { "array:for-each-pair([], [], [1])", "error:XPTY0004" },

    /* Atomization (2.4.2): $a?* ! data(.), at any depth */
    { "data([1, [2, (3, 4)], []]), data([x[1]]) instance of "
      "xs:untypedAtomic", "integer:1 integer:2 integer:3 integer:4 "
      "boolean:true" },
    { "[1] = 1, [1, 2] = 2, [] = 1, [[1]] eq 1, [] eq 1, [1] + 1, "
      "-[1], [2] * [3], ['a'] || ['b'], number([]), number(['4'])",
      "boolean:true boolean:true boolean:false boolean:true integer:2 "
      "integer:-1 integer:6 string:ab double:NaN double:4" },
    { "[1, 2] + 1", "error:XPTY0004" },
    { "[1, 2] eq 1", "error:XPTY0004" },
    { "['a'] || ['b', 'c']", "error:XPTY0004" },
    { "[1] to [3], [2] cast as xs:string, [2] castable as xs:integer, "
      "xs:integer(['5'])", "integer:1 integer:2 integer:3 string:2 "
      "boolean:true integer:5" },
    { "xs:integer([])", "" },
    { "[1, 2] cast as xs:integer", "error:XPTY0004" },
    { "sum([1, [2, 3]]), avg([1, 3]), max([1, 3]), "
      "distinct-values([1, 1, 2]), string-join(['a', ['b']], '-'), "
      "upper-case(['a']), contains(['abc'], ['b']), index-of([1, 2], 2)",
      "integer:6 decimal:2 integer:3 integer:1 integer:2 string:a-b "
      "string:A boolean:true integer:2" },
    { "map { [1]: 'one' }?1, map:get(map { 1: 'one' }, [1]), "
      "map:contains(map { 1: 0 }, [1]), map:keys(map:entry([2], 0)), "
      "map:size(map:remove(map { 1: 0 }, [1]))",
      "string:one string:one boolean:true integer:2 integer:0" },
    { "map:merge((), map { 'duplicates': ['use-last'] }) ! map:size(.)",
      "integer:0" },
    { "map { [1, 2]: 0 }", "error:XPTY0004" },
    { "map { []: 0 }", "error:XPTY0004" },
    { "data([map {}])", "error:FOTY0013" },
    { "[1, upper-case#1] = 1", "error:FOTY0013" },
    { "sort([[3], [1, 2]]), sort(([3], [1, 2]))",
      "[[integer:3], [integer:1, integer:2]] "
      "[integer:1, integer:2] [integer:3]" },

    /* Operations that reject an array */
    { "string([1])", "error:FOTY0014" },
    { "string([])", "error:FOTY0014" },
    { "[1] ! string()", "error:FOTY0014" },
    { "boolean([])", "error:FORG0006" },
    { "boolean([1])", "error:FORG0006" },
    { "if ([]) then 1 else 2", "error:FORG0006" },
    { "[] or false()", "error:FORG0006" },
    { "not([1])", "error:FORG0006" },
    { "boolean((x[1], [1]))", "boolean:true" },
    { "[x[1]] is x[1]", "error:XPTY0004" },
    { "[x[1]] | x", "error:XPTY0004" },
    { "[1]/x", "error:XPTY0019" },
    { "x/[1] ! array:size(.)", "integer:1 integer:1" },
    { "name([1])", "error:XPTY0004" },

    /* The array functions (F&O 3.1, 17.3) */
    { "array:size([]), array:size([(), ()]), array:get([1, (2, 3)], 2), "
      "array:get(['a'], xs:untypedAtomic('1'))",
      "integer:0 integer:2 integer:2 integer:3 string:a" },
    { "array:get([1], 0)", "error:FOAY0001" },
    { "array:get([1], 2)", "error:FOAY0001" },
    { "array:get([1], 1.0)", "error:XPTY0004" },
    { "array:get((), 1)", "error:XPTY0004" },
    { "array:get(map { 1: 2 }, 1)", "error:XPTY0004" },
    { "array:put([1, 2], 2, ('b', 'c')), array:put(['a'], 1, ())",
      "[integer:1, (string:b string:c)] [()]" },
    { "array:put([], 1, 'x')", "error:FOAY0001" },
    { "array:put([1], 2, 'x')", "error:FOAY0001" },
    { "let $a := [1, 2] return (array:put($a, 1, 0), $a)",
      "[integer:0, integer:2] [integer:1, integer:2]" },
    { "array:append([], ()), array:append([1], (2, 3)), "
      "array:append([1], [2])",
      "[()] [integer:1, (integer:2 integer:3)] [integer:1, [integer:2]]" },
    { "array:subarray([1, 2, 3], 2), array:subarray([1, 2, 3], 4), "
      "array:subarray([1, 2, 3], 2, 1), array:subarray([1, 2, 3], 4, 0), "
      "array:subarray([], 1), array:subarray([], 1, 0)",
      "[integer:2, integer:3] [] [integer:2] [] [] []" },
    { "array:subarray([1, 2, 3], 0)", "error:FOAY0001" },
    { "array:subarray([1, 2, 3], 5)", "error:FOAY0001" },
    { "array:subarray([1, 2, 3], 2, 3)", "error:FOAY0001" },
    { "array:subarray([1, 2, 3], 2, -1)", "error:FOAY0002" },
    /* Saxon's order of checks (D91): the start, then a negative length,
     * then the end; the sum never overflows */
    { "array:subarray([1], 5, -1)", "error:FOAY0001" },
    { "array:subarray([1], 1, -99999999999999999999)", "error:FOAY0002" },
    { "array:subarray([1], 1, 99999999999999999999)", "error:FOAY0001" },
    { "array:subarray([1], 2, 9223372036854775807)", "error:FOAY0001" },
    { "array:subarray([1], 99999999999999999999)", "error:FOAY0001" },
    { "array:remove([1, 2, 3], 2), array:remove([1, 2, 3], (3, 1)), "
      "array:remove([1, 2, 3], (2, 2, 2)), array:remove([1, 2], ()), "
      "array:remove([], ())",
      "[integer:1, integer:3] [integer:2] [integer:1, integer:3] "
      "[integer:1, integer:2] []" },
    { "array:remove([1, 2], (1, 3))", "error:FOAY0001" },
    { "array:remove([1, 2], 0)", "error:FOAY0001" },
    { "array:remove([], 1)", "error:FOAY0001" },
    { "array:remove([1, 2], xs:untypedAtomic('1')), "
      "array:remove([1, 2], [2])", "[integer:2] [integer:1]" },
    { "array:remove([1, 2], 1.0)", "error:XPTY0004" },
    { "array:insert-before([1, 2], 1, 0), array:insert-before([1, 2], 3, 9), "
      "array:insert-before([], 1, ()), array:insert-before([1], 2, (8, 9))",
      "[integer:0, integer:1, integer:2] [integer:1, integer:2, integer:9] "
      "[()] [integer:1, (integer:8 integer:9)]" },
    { "array:insert-before([1, 2], 4, 0)", "error:FOAY0001" },
    { "array:insert-before([1, 2], 0, 0)", "error:FOAY0001" },
    { "array:head([(1, 2), 3]), array:tail([1, 2, 3]), array:tail([1])",
      "integer:1 integer:2 [integer:2, integer:3] []" },
    { "array:head([])", "error:FOAY0001" },
    { "array:tail([])", "error:FOAY0001" },
    { "array:reverse([1, (2, 3), []]), array:reverse([])",
      "[[], (integer:2 integer:3), integer:1] []" },
    { "array:join(()), array:join(([1], [], [2, [3]])), "
      "array:join([()])", "[] [integer:1, integer:2, [integer:3]] [()]" },
    { "array:join((1, 2))", "error:XPTY0004" },
    { "array:for-each([1, (2, 3), ()], count#1), "
      "array:for-each([], boolean#1)",
      "[integer:1, integer:2, integer:0] []" },
    { "array:for-each([], error#0)", "error:XPTY0004" },
    { "array:for-each([1], function($a, $b) { $a })", "error:XPTY0004" },
    { "array:filter([1, 2, 3], function($m) { $m > 1 }), "
      "array:filter([(), 1], exists#1), "
      "array:filter([1, 2], function($m) { xs:untypedAtomic('true') })",
      "[integer:2, integer:3] [integer:1] [integer:1, integer:2]" },
    { "array:filter([1], function($m) { 1 })", "error:XPTY0004" },
    { "array:filter([1], function($m) { () })", "error:XPTY0004" },
    { "array:filter([1], function($m) { (true(), true()) })",
      "error:XPTY0004" },
    { "array:filter([1], function($m) { xs:untypedAtomic('yes') })",
      "error:FORG0001" },
    { "array:fold-left([1, 2, 3], (), function($a, $m) { ($m, $a) }), "
      "array:fold-left([], 'z', concat#2), "
      "array:fold-left([(1, 2), 3], 0, function($a, $m) { $a + count($m) })",
      "integer:3 integer:2 integer:1 string:z integer:3" },
    { "array:fold-right([1, 2, 3], (), function($m, $a) { ($a, $m) }), "
      "array:fold-right([], 'z', concat#2), "
      "array:fold-right(['a', 'b'], 'z', concat#2)",
      "integer:3 integer:2 integer:1 string:z string:abz" },
    { "array:fold-left([1], 0, function($a) { $a })", "error:XPTY0004" },
    { "array:for-each-pair([1, 2, 3], [4, 5], function($a, $b) "
      "{ $a + $b }), array:for-each-pair([], [1], concat#2), "
      "array:for-each-pair([(1, 2)], [()], function($a, $b) "
      "{ count(($a, $b)) })",
      "[integer:5, integer:7] [] [integer:2]" },
    { "array:sort([3, 1, 2]), array:sort([]), "
      "array:sort([(), 1, xs:double('NaN'), 0]), "
      "array:sort([(2, 1), (1, 3), 1])",
      "[integer:1, integer:2, integer:3] [] "
      "[(), double:NaN, integer:0, integer:1] "
      "[integer:1, (integer:1 integer:3), (integer:2 integer:1)]" },
    { "array:sort(['b', 'A', 'a'], " HTML_ASCII "), "
      "array:sort(['b', 'a'], ()), "
      "array:sort([[3], [1, 2]], (), function($m) { count($m?*) })",
      "[string:A, string:a, string:b] [string:a, string:b] "
      "[[integer:3], [integer:1, integer:2]]" },
    { "array:sort([1, 'a'])", "error:XPTY0004" },
    { "array:sort([1], (), function($a, $b) { $a })", "error:XPTY0004" },
    { "array:sort([], (), function($a, $b) { $a })", "error:XPTY0004" },
    { "array:sort([xs:QName('a')])", "[QName:a]" },
    { "array:sort([xs:QName('a'), xs:QName('b')])", "error:XPTY0004" },
    { "array:sort([1, 2], (), function($m) { error() })", "error:FOER0000" },
    { "array:flatten((1, [2, [3, (4, [])], map { 1: [5] }], [x[1]])), "
      "array:flatten(()), array:flatten([[], [()]])",
      "integer:1 integer:2 integer:3 integer:4 map:1 e:x#x1" },
    { "array:flatten(upper-case#1)", "function:fn:upper-case#1" },

    /* fn:apply (F&O 3.1, 16.2.7): the arity first, then the members as
     * arguments, converted as by a dynamic call */
    { "apply(concat#2, ['a', 'b']), apply(true#0, []), "
      "apply(function($a, $b) { $a * $b }, [6, 7]), "
      "apply(count#1, [(1, 2, 3)])",
      "string:ab boolean:true integer:42 integer:3" },
    { "apply([10, 20], [2]), apply(map { 'k': 'v' }, ['k']), "
      "apply(substring#2, [x[1], xs:untypedAtomic('2')])",
      "integer:20 string:v string:ne" },
    { "apply(concat#2, [1])", "error:FOAP0001" },
    { "apply(concat#3, [1, 2])", "error:FOAP0001" },
    { "apply(abs#1, [1, 2])", "error:FOAP0001" },
    { "apply(abs#1, ['x'])", "error:XPTY0004" },
    { "apply(abs#1, [(1, 2)])", "error:XPTY0004" },
    { "apply(1, [])", "error:XPTY0004" },
    { "apply(abs#1, (1))", "error:XPTY0004" },
    { "apply(function($a, $b, $c, $d, $e, $f, $g, $h, $i, $j) "
      "{ $a + $j }, array { 1 to 10 })", "integer:11" },

    /* map:find (F&O 3.1, 17.1.7): sequences and members in order,
     * entries in the order of map:keys (D86, D91), each matching value
     * before its search */
    { "map:find((), 1), map:find((1, 'a', x[1]), 1), map:find([], 1)",
      "[] [] []" },
    { "map:find(map { 1: 'a' }, 1.0e0), map:find(map { 1: 'a' }, '1')",
      "[string:a] []" },
    { "map:find(([map { 'k': 1 }, map { 'k': (2, 3) }], map { 'k': () }), "
      "'k')", "[integer:1, (integer:2 integer:3), ()]" },
    { "map:find(map { 'k': map { 'k': 1 } }, 'k')",
      "[map:1, integer:1]" },
    { "map:find(map { 1: [map { 1: 'deep' }, map { 2: map { 1: 'x' } }] }, "
      "1)", "[[map:1, map:1], string:deep, string:x]" },
    { "map:find(map { 1: (upper-case#1, map { 1: 'in' }) }, 1)",
      "[(function:fn:upper-case#1 map:1), string:in]" },
    { "map:find(map {}, ())", "error:XPTY0004" },
    { "map:find(map {}, (1, 2))", "error:XPTY0004" },
    { "map:find(map {}, map {})", "error:FOTY0013" },
    { "map:find(map { 1: 'a' }, [1]), map:find(map { 'a': 1 }, @a), "
      "map:find(map { '1': 1 }, @a)", "[string:a] [] [integer:1]" },

    /* deep-equal (F&O 3.1, 14.2.3): sizes, then members under the
     * collation */
    { "deep-equal([], []), deep-equal([1, [2]], [1, [2]]), "
      "deep-equal([(1, 2)], [1, 2]), deep-equal([], [()]), "
      "deep-equal([1], 1), deep-equal([1], map { 1: 1 })",
      "boolean:true boolean:true boolean:false boolean:false "
      "boolean:false boolean:false" },
    { "deep-equal(['a'], ['A'], " HTML_ASCII "), "
      "deep-equal([xs:double('NaN')], [xs:float('NaN')]), "
      "deep-equal([x[1]], [x[1]]), deep-equal([1], [1.0])",
      "boolean:true boolean:true boolean:true boolean:true" },
    /* A function item inside raises only when it is compared */
    { "deep-equal([1, upper-case#1], [2, upper-case#1])", "boolean:false" },
    { "deep-equal([1, upper-case#1], [1, upper-case#1])", "error:FOTY0015" },
    { "deep-equal([1], [1, upper-case#1])", "boolean:false" },
    /* The spec over Saxon: a function item that is not a map or an
     * array raises FOTY0015, also against an array */
    { "deep-equal([1], upper-case#1)", "error:FOTY0015" },
    { "deep-equal(upper-case#1, [1])", "error:FOTY0015" },
    /* The spec over Saxon: an unknown collation and a function item as
     * a key */
    { "array:sort([1], 'http://unknown/collation')", "error:FOCH0002" },
    { "array:sort([], 'http://unknown/collation')", "error:FOCH0002" },
    { "array:sort([1, 2], (), function($x) { upper-case#1 })",
      "error:FOTY0013" },

    /* Not implemented yet */
    { "analyze-string('a', 'b')", "error:UNSUPPORTED" },
    { "'a' => analyze-string('b')", "error:UNSUPPORTED" },
};

static xmlDocPtr
parseDoc(const char *xml) {
    xmlDocPtr doc = xmlReadMemory(xml, (int) strlen(xml), "test.xml", NULL,
                                  XML_PARSE_NOENT);

    check(doc != NULL, "test document parsed");
    return(doc);
}

/* Every case optimized, as by default, and without optimizing: the
 * results must be the same */
static void
testCases(void) {
    xmlDocPtr doc = parseDoc(xp3TestDoc);
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3StaticContext *plain = xp3NewStaticContext();
    size_t i;

    if ((doc == NULL) || (ctx == NULL) || (plain == NULL) ||
        (xp3SetContextNode(ctx, xmlDocGetRootElement(doc)) < 0)) {
        check(0, "dynamic context set up");
    } else {
        plain->noOptimize = 1;
        for (i = 0; i < sizeof(xp3Cases) / sizeof(xp3Cases[0]); i++) {
            checkEval(NULL, ctx, xp3Cases[i].expr, xp3Cases[i].expected);
            checkEval(plain, ctx, xp3Cases[i].expr, xp3Cases[i].expected);
        }
    }
    xp3FreeStaticContext(plain);
    xp3FreeDynamicContext(ctx);
    xmlFreeDoc(doc);
}

/*
 * Constants are shared by every evaluation of a compiled expression,
 * which may run in several threads: their counts must never change,
 * and results must outlive the expression.
 */
static void
testConstants(void) {
    xp3Expr *expr = xp3Compile(NULL, BAD_CAST "(1, 'a', 2.5)", NULL);
    xp3Sequence *kept = NULL;
    xp3Item item;
    char actual[128];
    int i;

    if ((expr == NULL) || (expr->constantCount != 1) ||
        (expr->ast->root->kind != XP3_AST_CONSTANT)) {
        check(0, "the expression is one constant");
        xp3FreeExpr(expr);
        return;
    }
    for (i = 0; i < 1000; i++) {
        xp3Sequence *result = xp3Evaluate(expr, NULL, NULL);

        if (result == NULL) {
            check(0, "a constant evaluates");
            break;
        }
        if (kept == NULL)
            kept = result;
        else
            xp3FreeSequence(result);
    }
    check(expr->constants[0]->refs == XP3_REFS_CONSTANT,
          "the count of a constant never changes");
    check((xp3ValueItemAt(expr->constants[0], 1, &item) > 0) &&
          (item.u.atomic->refs == XP3_REFS_CONSTANT),
          "nor those of its atomic values");
    check((kept != NULL) && (kept != expr->constants[0]),
          "a result is not the constant itself");
    xp3FreeExpr(expr);
    describe(kept, actual, sizeof(actual));
    check(strcmp(actual, "integer:1 string:a decimal:2.5") == 0,
          "a result outlives its expression");
    xp3FreeSequence(kept);
}

/*
 * Effective boolean values of types expressions can't produce yet
 */

static void
checkBoolean(xp3Atomic *atomic, xp3ErrCode code, int expected,
             const char *what) {
    xp3Value *value;
    int result = -1;

    if (atomic == NULL) {
        check(0, what);
        return;
    }
    value = xp3ValueSingle(xp3ItemFromAtomic(atomic));
    check((value != NULL) && (xp3EffectiveBoolean(value, &result) == code) &&
          ((code != XP3_ERR_OK) || (result == expected)), what);
    xp3ValueUnref(value);
}

static void
testEffectiveBoolean(void) {
    checkBoolean(xp3AtomicNewBoolean(1), XP3_ERR_OK, 1, "true");
    checkBoolean(xp3AtomicNewBoolean(0), XP3_ERR_OK, 0, "false");
    checkBoolean(xp3AtomicNewFloat(0.5f), XP3_ERR_OK, 1, "float");
    checkBoolean(xp3AtomicNewFloat(0.0f), XP3_ERR_OK, 0, "float zero");
    checkBoolean(xp3AtomicNewFloat(xp3DoubleNaN()), XP3_ERR_OK, 0,
                 "float NaN");
    checkBoolean(xp3AtomicNewDouble(xp3DoubleNaN()), XP3_ERR_OK, 0,
                 "double NaN");
    checkBoolean(xp3AtomicNewDouble(-0.0), XP3_ERR_OK, 0, "double -0");
    checkBoolean(xp3AtomicNewString(XP3_TYPE_ANY_URI, BAD_CAST "u", 1),
                 XP3_ERR_OK, 1, "anyURI");
    checkBoolean(xp3AtomicNewString(XP3_TYPE_UNTYPED_ATOMIC, BAD_CAST "", 0),
                 XP3_ERR_OK, 0, "empty untypedAtomic");
    checkBoolean(xp3AtomicNewString(XP3_TYPE_TOKEN, BAD_CAST "t", 1),
                 XP3_ERR_OK, 1, "a type derived from string");
    checkBoolean(xp3AtomicNewBinary(XP3_TYPE_HEX_BINARY,
                                    (const unsigned char *) "a", 1),
                 XP3_ERR_FORG0006, 0, "hexBinary has none");
    checkBoolean(xp3AtomicNewQName(NULL, NULL, BAD_CAST "q"),
                 XP3_ERR_FORG0006, 0, "QName has none");
}

/* Build an expression from a head, a part repeated and a tail */
static char *
repeatExpr(const char *head, const char *part, size_t count,
           const char *tail) {
    size_t size = strlen(head) + strlen(part) * count + strlen(tail) + 1;
    char *expr = xmlMalloc(size);
    size_t used;
    size_t i;

    if (expr == NULL)
        return(NULL);
    used = (size_t) snprintf(expr, size, "%s", head);
    for (i = 0; i < count; i++)
        used += (size_t) snprintf(expr + used, size - used, "%s", part);
    snprintf(expr + used, size - used, "%s", tail);
    return(expr);
}

static void
checkRepeated(const char *head, const char *part, size_t count,
              const char *tail, const char *expected, const char *what) {
    char *expr = repeatExpr(head, part, count, tail);
    char actual[64];

    if (expr == NULL) {
        check(0, what);
        return;
    }
    run(NULL, NULL, expr, actual, sizeof(actual));
    if (strcmp(actual, expected) != 0) {
        xp3TestFail("%s: %s", what, actual);
    }
    xmlFree(expr);
}

/* Values past the limit of decimal digits */
static void
testHugeNumbers(void) {
    char *digits = repeatExpr("", "9", 60000, "");
    char *expr;
    char actual[64];
    size_t size;

    if (digits == NULL) {
        check(0, "digits allocated");
        return;
    }
    size = 2 * strlen(digits) + 4;
    expr = xmlMalloc(size);
    if (expr != NULL) {
        snprintf(expr, size, "%s * %s", digits, digits);
        run(NULL, NULL, expr, actual, sizeof(actual));
        check(strcmp(actual, "error:FOAR0002") == 0,
              "a product with too many digits overflows");
        xmlFree(expr);
    }
    xmlFree(digits);
    checkRepeated("'", "7", XP3_DECIMAL_MAX_DIGITS + 10,
                  "' cast as xs:integer", "error:FOCA0003",
                  "a string with too many digits for an integer");
    checkRepeated("'", "7", XP3_DECIMAL_MAX_DIGITS + 10,
                  "' cast as xs:decimal", "error:FOCA0001",
                  "a string with too many digits for a decimal");
    checkRepeated("sum((1, ", "9", XP3_DECIMAL_MAX_DIGITS, "))",
                  "error:FOAR0002", "a sum past the limit of digits");
    checkRepeated("avg((1, ", "9", XP3_DECIMAL_MAX_DIGITS, "))",
                  "error:FOAR0002", "an average past the limit of digits");
    checkRepeated("round(", "9", XP3_DECIMAL_MAX_DIGITS, ", -1)",
                  "error:FOAR0002", "rounding up past the limit of digits");
    checkRepeated("round(", "9", XP3_DECIMAL_MAX_DIGITS,
                  ", -99999999999)", "integer:0",
                  "rounding to a unit beyond the limit of digits");
    checkRepeated("floor(-0.", "9", XP3_DECIMAL_MAX_DIGITS - 1, ")",
                  "decimal:-1", "the floor of a long fraction");
}

/*
 * Exact decimals of doubles and floats
 *
 * For random finite doubles and floats $d, xs:decimal($d) reads back
 * as $d, its digits are those of an oracle, and xs:integer of it is
 * xs:integer($d). The oracle works from the bits of the double with
 * one decimal digit per byte, so it shares nothing with the library:
 * not frexp(), not the base-10^9 limbs of xp3decimal.c, and not
 * snprintf(), whose "%.1074f" is exact with glibc and macOS but not
 * with every C library the tests run with.
 */

#define XP3_EXACT_SAMPLES 2000

/* Digits of m * 5^1074, the longest coefficient: at most 16 + 751 */
#define XP3_ORACLE_DIGITS 800

/* "-0." and 1074 digits after the point, at most */
#define XP3_ORACLE_SIZE 1100

/* xorshift64, for repeatable random tests */
static uint64_t exactRandomState = UINT64_C(0x9E3779B97F4A7C15);

static uint64_t
exactRandom(void) {
    exactRandomState ^= exactRandomState << 13;
    exactRandomState ^= exactRandomState >> 7;
    exactRandomState ^= exactRandomState << 17;
    return(exactRandomState);
}

/*
 * A random finite double: a quarter with any exponent, a quarter
 * subnormal or at the bottom of the normal range, and half between
 * 2^-70 and 2^71, where most numbers in documents are.
 */
static double
randomFiniteDouble(void) {
    uint64_t bits = exactRandom();
    uint64_t kind = exactRandom() % 4;
    uint64_t biased;
    double value;

    if (kind == 0)
        biased = exactRandom() % 2047;
    else if (kind == 1)
        biased = exactRandom() % 3;
    else
        biased = 1023 - 70 + exactRandom() % 141;
    bits &= ~(UINT64_C(0x7FF) << 52);
    bits |= biased << 52;
    memcpy(&value, &bits, sizeof(value));
    return(value);
}

/* A random finite float, widened to a double, chosen in the same way */
static double
randomFiniteFloat(void) {
    uint32_t bits = (uint32_t) exactRandom();
    uint64_t kind = exactRandom() % 4;
    uint32_t biased;
    float value;

    if (kind == 0)
        biased = (uint32_t) (exactRandom() % 255);
    else if (kind == 1)
        biased = (uint32_t) (exactRandom() % 3);
    else
        biased = (uint32_t) (127 - 30 + exactRandom() % 61);
    bits &= ~((uint32_t) 0xFF << 23);
    bits |= biased << 23;
    memcpy(&value, &bits, sizeof(value));
    return((double) value);
}

/*
 * The canonical xs:decimal of the exact value of a finite double. The
 * double is m * 2^e, read from its bits. For e >= 0, m is doubled e
 * times. Otherwise it is multiplied by 5 -e times and has -e digits
 * after the point, since 2^-1 is 5 * 10^-1.
 */
static void
oracleExactDecimal(double value, char *out) {
    unsigned char digits[XP3_ORACLE_DIGITS];    /* least significant first */
    uint64_t bits;
    uint64_t significand;
    int biased;
    int exponent;
    int factor = 2;
    int times;
    int point = 0;                              /* digits after the point */
    int first = 0;                              /* lowest digit kept */
    int count = 0;
    int i;
    int j;

    memcpy(&bits, &value, sizeof(bits));
    biased = (int) ((bits >> 52) & 0x7FF);
    significand = bits & ((UINT64_C(1) << 52) - 1);
    if (biased == 0) {
        exponent = -1074;
    } else {
        significand |= UINT64_C(1) << 52;
        exponent = biased - 1075;
    }
    if (significand == 0) {
        strcpy(out, "0");
        return;
    }
    while (significand > 0) {
        digits[count++] = (unsigned char) (significand % 10);
        significand /= 10;
    }

    times = exponent;
    if (exponent < 0) {
        factor = 5;
        times = -exponent;
        point = -exponent;
    }
    for (i = 0; i < times; i++) {
        int carry = 0;

        for (j = 0; j < count; j++) {
            int product = digits[j] * factor + carry;

            digits[j] = (unsigned char) (product % 10);
            carry = product / 10;
        }
        if (carry > 0)
            digits[count++] = (unsigned char) carry;
    }

    /* Zeros at the end of the fraction carry no value */
    while ((point > 0) && (digits[first] == 0)) {
        first++;
        point--;
    }

    if (bits >> 63)
        *out++ = '-';
    if (count - first <= point) {
        *out++ = '0';
    } else {
        for (i = count - 1; i >= first + point; i--)
            *out++ = (char) ('0' + digits[i]);
    }
    if (point > 0) {
        *out++ = '.';
        for (i = first + point - 1; i >= first; i--) {
            if (i < count)
                *out++ = (char) ('0' + digits[i]);
            else
                *out++ = '0';
        }
    }
    *out = 0;
}

/* Whether item i of a result has the string value expected */
static int
itemIs(const xp3Sequence *result, size_t i, const char *expected) {
    xmlChar *str = xp3SequenceStringValue(result, i);
    int same = (str != NULL) && (strcmp((const char *) str, expected) == 0);

    xmlFree(str);
    return(same);
}

static void
testExactDecimals(void) {
    static const char doubleChecks[] =
        "xs:double(xs:decimal($d)) eq $d, string(xs:decimal($d)), "
        "xs:integer(xs:decimal($d)) eq xs:integer($d)";
    static const char floatChecks[] =
        "let $f := xs:float($d) return (xs:double(xs:decimal($f)) eq $f, "
        "string(xs:decimal($f)), "
        "xs:integer(xs:decimal($f)) eq xs:integer($f))";
    xp3StaticContext *sctx = xp3NewStaticContext();
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3Expr *doubleExpr = NULL;
    xp3Expr *floatExpr = NULL;
    char expected[XP3_ORACLE_SIZE];
    int bad = 0;
    int i;

    if ((sctx == NULL) || (ctx == NULL) ||
        (xp3DeclareVariable(sctx, NULL, BAD_CAST "d") < 0)) {
        check(0, "exact decimal test set up");
        goto done;
    }
    doubleExpr = xp3Compile(sctx, BAD_CAST doubleChecks, NULL);
    floatExpr = xp3Compile(sctx, BAD_CAST floatChecks, NULL);
    if ((doubleExpr == NULL) || (floatExpr == NULL)) {
        check(0, "exact decimal checks compiled");
        goto done;
    }

    for (i = 0; i < XP3_EXACT_SAMPLES; i++) {
        const char *kind = "double";
        xp3Expr *expr = doubleExpr;
        xp3Sequence *bound;
        xp3Sequence *result = NULL;
        double value;
        int ok;

        if (i % 2 == 1) {
            value = randomFiniteFloat();
            expr = floatExpr;
            kind = "float";
        } else {
            value = randomFiniteDouble();
        }
        bound = xp3NewDoubleSequence(&value, 1);
        if ((bound != NULL) &&
            (xp3BindVariable(ctx, NULL, BAD_CAST "d", bound) == 0))
            result = xp3Evaluate(expr, ctx, NULL);
        xp3FreeSequence(bound);

        oracleExactDecimal(value, expected);
        ok = (result != NULL) && (xp3SequenceLength(result) == 3) &&
             itemIs(result, 0, "true") && itemIs(result, 1, expected) &&
             itemIs(result, 2, "true");
        if (!ok) {
            bad++;
            if (bad == 1)
                fprintf(stderr, "first failing %s: %.17g, expected %.80s\n",
                        kind, value, expected);
        }
        xp3FreeSequence(result);
    }
    check(bad == 0, "random doubles and floats cast to their exact "
          "decimals, which read back and truncate as the numbers do");

done:
    xp3FreeExpr(doubleExpr);
    xp3FreeExpr(floatExpr);
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(sctx);
}

/*
 * Operations on values no expression can make yet
 */
static void
testQNameComparison(void) {
    xp3Atomic *first = xp3AtomicNewQName(BAD_CAST "urn:a", BAD_CAST "p",
                                         BAD_CAST "l");
    xp3Atomic *same = xp3AtomicNewQName(BAD_CAST "urn:a", BAD_CAST "q",
                                        BAD_CAST "l");
    xp3Atomic *other = xp3AtomicNewQName(NULL, NULL, BAD_CAST "l");
    xp3Atomic *negated = NULL;
    int result = -1;

    if ((first == NULL) || (same == NULL) || (other == NULL)) {
        check(0, "QNames created");
    } else {
        check((xp3CompareAtomics(XP3_OP_VAL_EQ, first, same, XP3_XPATH_31,
                                 NULL, &result) == XP3_ERR_OK) &&
              (result == 1),
              "QNames with the same URI and local name are equal");
        check((xp3CompareAtomics(XP3_OP_GEN_NE, first, other, XP3_XPATH_31,
                                 NULL, &result) == XP3_ERR_OK) &&
              (result == 1),
              "QNames in different namespaces differ");
        check(xp3CompareAtomics(XP3_OP_VAL_LT, first, same, XP3_XPATH_31,
                                NULL, &result) == XP3_ERR_XPTY0004,
              "QNames have no order");
        check((xp3NegateNumber(first, &negated) == XP3_ERR_XPTY0004) &&
              (negated == NULL), "a QName can't be negated");
    }
    xp3AtomicUnref(first);
    xp3AtomicUnref(same);
    xp3AtomicUnref(other);
}

/* A literal with more digits than decimals have */
static void
testHugeLiteral(void) {
    size_t digits = XP3_DECIMAL_MAX_DIGITS + 10;
    char *expr = xmlMalloc(digits + 1);
    char actual[64];

    if (expr == NULL) {
        check(0, "huge literal allocated");
        return;
    }
    memset(expr, '7', digits);
    expr[digits] = 0;
    run(NULL, NULL, expr, actual, sizeof(actual));
    check(strcmp(actual, "error:XPDY0130") == 0, "an integer too long");
    xmlFree(expr);
}

/*
 * Long lists of bindings are not nesting, so the parser's depth limit
 * doesn't bound them; evaluating them must not recurse per binding.
 */
static void
checkManyBindings(const char *head, const char *part, const char *tail,
                  const char *expected) {
    size_t count = 50000;
    size_t size = strlen(head) + strlen(part) * count + strlen(tail) + 1;
    char *expr = xmlMalloc(size);
    char actual[64];
    size_t used;
    size_t i;

    if (expr == NULL) {
        check(0, "long expression allocated");
        return;
    }
    used = (size_t) snprintf(expr, size, "%s", head);
    for (i = 0; i < count; i++)
        used += (size_t) snprintf(expr + used, size - used, "%s", part);
    snprintf(expr + used, size - used, "%s", tail);
    run(NULL, NULL, expr, actual, sizeof(actual));
    if (strcmp(actual, expected) != 0) {
        xp3TestFail("%s with %lu bindings: %s", head,
                    (unsigned long) count, actual);
    }
    xmlFree(expr);
}

static void
testManyBindings(void) {
    checkManyBindings("for $a in 1", ", $b in (1, 2)[1]", " return $b",
                      "integer:1");
    checkManyBindings("let $a := 1", ", $a := ($a, 1)[1]", " return $a",
                      "integer:1");
    checkManyBindings("some $a in 1", ", $b in 1", " satisfies $b",
                      "boolean:true");
    checkManyBindings("every $a in 1", ", $b in 1", " satisfies 0",
                      "boolean:false");
    /* Each binding refers back to the first, which static analysis
     * once found by walking back through all the others */
    checkManyBindings("for $first in 1", ", $b in $first", " return $b",
                      "integer:1");
}

/*
 * The focus
 */

static void
testFocus(void) {
    xmlDocPtr doc = parseDoc("<r xmlns:p='urn:p'>a<![CDATA[b]]>c</r>");
    xmlNodePtr loose = xmlNewNode(NULL, BAD_CAST "loose");
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xmlNodePtr root;

    if ((doc == NULL) || (ctx == NULL) || (loose == NULL)) {
        check(0, "focus test set up");
        goto done;
    }
    root = xmlDocGetRootElement(doc);

    checkEval(NULL, ctx, "x", "error:XPDY0002");
    checkEval(NULL, ctx, ".", "error:XPDY0002");
    checkEval(NULL, ctx, "/", "error:XPDY0002");
    checkEval(NULL, ctx, "1", "integer:1");
    checkEval(NULL, NULL, "(1, 2)[2]", "integer:2");
    checkEval(NULL, NULL, "x", "error:XPDY0002");

    check(xp3SetContextNode(ctx, root) == 0, "context node set");
    checkEval(NULL, ctx, "text()", "t:abc");
    check(xp3SetContextNode(ctx, root->last) == 0,
          "a later node of a text run as the context node");
    checkEval(NULL, ctx, ".", "t:abc");
    check(xp3SetContextNode(ctx, root->children->next) == 0,
          "a CDATA section as the context node");
    checkEval(NULL, ctx, "..", "e:r");
    check(xp3SetContextNode(ctx, (xmlNodePtr) root->nsDef) == -1,
          "no namespace declaration as the context node");
    check(xp3SetContextNode(NULL, root) == -1, "no context");
    check(xp3SetContextNode(ctx, NULL) == 0, "context node cleared");
    checkEval(NULL, ctx, ".", "error:XPDY0002");

    check(xp3SetContextNode(ctx, loose) == 0, "a node without document");
    checkEval(NULL, ctx, ".", "e:loose");
    checkEval(NULL, ctx, "/", "error:XPDY0050");
    checkEval(NULL, ctx, "//x", "error:XPDY0050");

done:
    xp3FreeDynamicContext(ctx);
    xmlFreeNode(loose);
    xmlFreeDoc(doc);
}

/*
 * Functions that read the focus raise XPDY0002 without one, also in a
 * folded subexpression; the others don't need it.
 */
static void
testFunctionFocus(void) {
    checkEval(NULL, NULL, "position()", "error:XPDY0002");
    checkEval(NULL, NULL, "last()", "error:XPDY0002");
    checkEval(NULL, NULL, "string()", "error:XPDY0002");
    checkEval(NULL, NULL, "data()", "error:XPDY0002");
    checkEval(NULL, NULL, "number()", "error:XPDY0002");
    checkEval(NULL, NULL, "string-length()", "error:XPDY0002");
    checkEval(NULL, NULL, "normalize-space()", "error:XPDY0002");
    checkEval(NULL, NULL, "name()", "error:XPDY0002");
    checkEval(NULL, NULL, "local-name()", "error:XPDY0002");
    checkEval(NULL, NULL, "namespace-uri()", "error:XPDY0002");
    checkEval(NULL, NULL, "node-name()", "error:XPDY0002");
    checkEval(NULL, NULL, "root()", "error:XPDY0002");
    checkEval(NULL, NULL, "has-children()", "error:XPDY0002");
    checkEval(NULL, NULL, "path()", "error:XPDY0002");
    checkEval(NULL, NULL, "lang('en')", "error:XPDY0002");
    checkEval(NULL, NULL, "base-uri()", "error:XPDY0002");
    checkEval(NULL, NULL, "document-uri()", "error:XPDY0002");
    checkEval(NULL, NULL, "generate-id()", "error:XPDY0002");
    checkEval(NULL, NULL, "('ab', ' c ') ! string-length()",
              "integer:2 integer:3");
    checkEval(NULL, NULL, "(' a ', 'b') ! normalize-space()",
              "string:a string:b");
    checkEval(NULL, NULL, "(1, 2)[position() = 2]", "integer:2");
    checkEval(NULL, NULL, "(1, 2) ! string()", "string:1 string:2");
    checkEval(NULL, NULL, "('1', 'a') ! number()", "double:1 double:NaN");
    checkEval(NULL, NULL, "count((1, 2))", "integer:2");
    /* A reference made without a focus can be made, not called */
    checkEval(NULL, NULL, "exists(name#0), exists(lang(?))",
              "boolean:true boolean:true");
    checkEval(NULL, NULL, "name#0()", "error:XPDY0002");
    checkEval(NULL, NULL, "lang(?)('en')", "error:XPDY0002");
    checkEval(NULL, NULL, "function-lookup(xs:QName('fn:string'), 0)()",
              "error:XPDY0002");
    checkEval(NULL, NULL, "('a', 'bc') ! string-length#0 ! .()",
              "integer:1 integer:2");
    /* fn:function-lookup#2 captures the focus too, and the function it
     * finds the focus of the lookup (F&O 3.1, 16.1.1, "The rule applies
     * recursively"); Saxon-HE 12.5 gives 1, and 1 1 1 */
    checkEval(NULL, NULL, "let $fl := function-lookup#2 "
              "return $fl(xs:QName('fn:position'), 0)()", "error:XPDY0002");
    checkEval(NULL, NULL, "(10, 20, 30) ! "
              "function-lookup(xs:QName('fn:function-lookup'), 2)"
              "(xs:QName('fn:position'), 0)()",
              "integer:1 integer:2 integer:3");
    checkEval(NULL, NULL, "let $p := position#0 return (1, 2) ! $p()",
              "error:XPDY0002");
}

/* Binary values are ordered from XPath 3.1 on, so fn:max can't
 * compare them before */
static void
testAggregateLevels(void) {
    xp3StaticContext *sctx = xp3NewStaticContext();

    if ((sctx == NULL) ||
        (xp3SetStaticContextLanguageLevel(sctx, XP3_XPATH_30) < 0)) {
        check(0, "static context at level 3.0");
    } else {
        checkEval(sctx, NULL, "max((xs:hexBinary('0A'), "
                  "xs:hexBinary('0B')))", "error:FORG0006");
        checkEval(sctx, NULL, "max(xs:hexBinary('0A'))", "error:FORG0006");
        checkEval(sctx, NULL, "max((true(), false()))", "boolean:true");
    }
    xp3FreeStaticContext(sctx);
}

/* fn:string-join#1 comes with XPath 3.0, fn:tokenize#1 and
 * fn:contains-token with 3.1 */
static void
testStringLevels(void) {
    xp3StaticContext *sctx = xp3NewStaticContext();

    if ((sctx == NULL) ||
        (xp3SetStaticContextLanguageLevel(sctx, XP3_XPATH_20) < 0)) {
        check(0, "static context at level 2.0");
    } else {
        checkEval(sctx, NULL, "string-join(('a', 'b'))", "error:XPST0017");
        checkEval(sctx, NULL, "string-join(('a', 'b'), '-')", "string:a-b");
        checkEval(sctx, NULL, "tokenize('a b')", "error:XPST0017");
        checkEval(sctx, NULL, "contains-token('a b', 'a')",
                  "error:XPST0017");
        /* The regular expression functions are there, without the q
         * flag, which XPath 3.0 added */
        checkEval(sctx, NULL, "tokenize('a b', ' '), matches('a', 'A', 'i')",
                  "string:a string:b boolean:true");
        checkEval(sctx, NULL, "matches('a.', '.', 'q')", "error:FORX0001");
        checkEval(sctx, NULL, "replace('a', 'a', '$', 'q')",
                  "error:FORX0001");
    }
    if ((sctx != NULL) &&
        (xp3SetStaticContextLanguageLevel(sctx, XP3_XPATH_30) == 0)) {
        checkEval(sctx, NULL, "string-join(('a', 'b'))", "string:ab");
        checkEval(sctx, NULL, "tokenize('a b')", "error:XPST0017");
        checkEval(sctx, NULL, "replace('a', 'a', '$', 'q')", "string:$");
    }
    xp3FreeStaticContext(sctx);
}

/*
 * fn:deep-equal on nodes (F&O 3.1, 14.2.3): pairs that differ in one
 * respect. A comment or processing instruction between two texts
 * counts only by splitting them; attributes are a set.
 */
static const char xp3DeepDoc[] =
    "<t>"
    "<p><e a='1' b='2'>x<!--c-->y<f/></e></p>"
    "<q><e b='2' a='1'>x<?pi?>y<f/></e></q>"
    "<r><e a='1' b='2'>xy<f/></e></r>"
    "<s><e a='1' b='3'>x<!--c-->y<f/></e></s>"
    "<u><e a='1'>x<!--c-->y<f/></e></u>"
    "<v xmlns:n='urn:n'><n:e a='1' b='2'>x<!--c-->y<f/></n:e></v>"
    "<g xmlns:m='urn:n'><m:e a='1' b='2'>x<!--c-->y<f/></m:e></g>"
    "<w><e a='1' b='2'>X<!--c-->Y<f/></e></w>"
    "<k xmlns:n='urn:n'><e n:a='1'/></k><l><e a='1'/></l>"
    "<m><e a1='1' a2='2' a3='3' a4='4' a5='5' a6='6' a7='7' a8='8' "
    "a9='9'/></m>"
    "<n><e a9='9' a8='8' a7='7' a6='6' a5='5' a4='4' a3='3' a2='2' "
    "a1='1'/></n>"
    "<o><e a9='9' a8='8' a7='7' a6='6' a5='5' a4='4' a3='3' a2='2' "
    "a1='0'/></o>"
    "<h><e a='1' b='2'>x<!--c-->y<f><i/></f></e></h>"
    "</t>";

static const xp3EvalCase xp3DeepCases[] = {
    { "deep-equal(p/e, q/e), deep-equal(p/e, r/e), deep-equal(p/e, s/e), "
      "deep-equal(p/e, u/e), deep-equal(p/e, v/*), deep-equal(v/*, g/*)",
      "boolean:true boolean:false boolean:false boolean:false "
      "boolean:false boolean:true" },
    { "deep-equal(p/e, w/e), deep-equal(p/e, w/e, " HTML_ASCII "), "
      "deep-equal(m/e, n/e), deep-equal(m/e, o/e), deep-equal(k/e, l/e), "
      "deep-equal(p/e, h/e), deep-equal(h/e, p/e)",
      "boolean:false boolean:true boolean:true boolean:false "
      "boolean:false boolean:false boolean:false" },
    { "deep-equal(p, q), deep-equal(p/e/text(), q/e/text()), "
      "deep-equal(p/e/comment(), s/e/comment()), "
      "deep-equal(p/e/comment(), q/e/processing-instruction()), "
      "deep-equal(p/e/@a, q/e/@a), deep-equal(p/e/@a, p/e/@b)",
      "boolean:false boolean:true boolean:true boolean:false "
      "boolean:true boolean:false" },
    { "deep-equal((p/e, 1), (q/e, 1)), deep-equal((1, 2), 1), "
      "deep-equal(p/e, 'x'), deep-equal(p/e/f, h/e/f/i)",
      "boolean:true boolean:false boolean:false boolean:false" }
};

static void
testDeepEqual(void) {
    xmlDocPtr doc = parseDoc(xp3DeepDoc);
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3StaticContext *plain = xp3NewStaticContext();
    size_t i;

    if ((doc == NULL) || (ctx == NULL) || (plain == NULL) ||
        (xp3SetContextNode(ctx, xmlDocGetRootElement(doc)) < 0)) {
        check(0, "deep-equal test set up");
    } else {
        plain->noOptimize = 1;
        for (i = 0; i < sizeof(xp3DeepCases) / sizeof(xp3DeepCases[0]);
             i++) {
            checkEval(NULL, ctx, xp3DeepCases[i].expr,
                      xp3DeepCases[i].expected);
            checkEval(plain, ctx, xp3DeepCases[i].expr,
                      xp3DeepCases[i].expected);
        }
    }
    xp3FreeStaticContext(plain);
    xp3FreeDynamicContext(ctx);
    xmlFreeDoc(doc);
}

/*
 * The names of nodes (F&O 3.1, 2.1 and 13.1 to 13.3): elements with a
 * prefix, in a default namespace and in none, attributes with and
 * without a prefix, and the nodes without a name. The second element
 * has the namespace of the first under another prefix.
 */
static const char xp3NameDoc[] =
    "<r xmlns:p='urn:p' p:a='1' b='2'>"
    "<p:e/><q:e xmlns:q='urn:p'/><e/>"
    "<d xmlns='urn:d'><f/></d>"
    "text<!--c--><?t v?>"
    "</r>";

static const xp3EvalCase xp3NameCases[] = {
    { "name(*[1]), local-name(*[1]), namespace-uri(*[1]), node-name(*[1])",
      "string:p:e string:e anyURI:urn:p QName:p:e" },
    { "node-name(*[1]) eq node-name(*[2]), "
      "node-name(*[1]) eq node-name(*[3]), name(*[2])",
      "boolean:true boolean:false string:q:e" },
    { "name(*[4]), local-name(*[4]), namespace-uri(*[4]), node-name(*[4]), "
      "name(*[4]/*), namespace-uri(*[4]/*)",
      "string:d string:d anyURI:urn:d QName:d string:f anyURI:urn:d" },
    { "name(*[3]), local-name(*[3]), namespace-uri(*[3]), node-name(*[3])",
      "string:e string:e anyURI: QName:e" },
    { "name(@*[1]), local-name(@*[1]), namespace-uri(@*[1]), "
      "node-name(@*[1]), name(@*[2]), local-name(@*[2]), "
      "namespace-uri(@*[2]), node-name(@*[2])",
      "string:p:a string:a anyURI:urn:p QName:p:a string:b string:b "
      "anyURI: QName:b" },
    { "name(processing-instruction()), "
      "local-name(processing-instruction()), "
      "namespace-uri(processing-instruction()), "
      "node-name(processing-instruction())",
      "string:t string:t anyURI: QName:t" },
    { "(/, text(), comment()) ! (name(.), local-name(.), namespace-uri(.), "
      "count(node-name(.)))",
      "string: string: anyURI: integer:0 string: string: anyURI: integer:0 "
      "string: string: anyURI: integer:0" },
    { "name(()), local-name(()), namespace-uri(()), node-name(())",
      "string: string: anyURI:" },
    { "namespace-uri(*[1]) instance of xs:anyURI, "
      "node-name(*[1]) instance of xs:QName, name(*[1]) instance of xs:string",
      "boolean:true boolean:true boolean:true" },

    /* The context item for the forms without an argument */
    { "name(), local-name(), namespace-uri(), node-name()",
      "string:r string:r anyURI: QName:r" },
    { "(*, @*, processing-instruction()) ! name()",
      "string:p:e string:q:e string:e string:d string:p:a string:b "
      "string:t" },
    { "(*[1], @*[1], *[3]) ! namespace-uri(), (*[4], text()) ! local-name(), "
      "(*[1], comment(), processing-instruction()) ! node-name()",
      "anyURI:urn:p anyURI:urn:p anyURI: string:d string: QName:p:e "
      "QName:t" },
    { "/ ! name(), / ! local-name(), / ! namespace-uri(), / ! node-name()",
      "string: string: anyURI:" },
    { "1 ! name()", "error:XPTY0004" },
    { "'a' ! local-name()", "error:XPTY0004" },
    { "1 ! namespace-uri()", "error:XPTY0004" },
    { "1 ! node-name()", "error:XPTY0004" },
    { "name(1)", "error:XPTY0004" },
    { "local-name(*)", "error:XPTY0004" }
};

static void
testNodeNames(void) {
    xmlDocPtr doc = parseDoc(xp3NameDoc);
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3StaticContext *plain = xp3NewStaticContext();
    xp3StaticContext *level20 = xp3NewStaticContext();
    size_t i;

    if ((doc == NULL) || (ctx == NULL) || (plain == NULL) ||
        (level20 == NULL) ||
        (xp3SetStaticContextLanguageLevel(level20, XP3_XPATH_20) < 0) ||
        (xp3SetContextNode(ctx, xmlDocGetRootElement(doc)) < 0)) {
        check(0, "node name test set up");
    } else {
        plain->noOptimize = 1;
        for (i = 0; i < sizeof(xp3NameCases) / sizeof(xp3NameCases[0]);
             i++) {
            checkEval(NULL, ctx, xp3NameCases[i].expr,
                      xp3NameCases[i].expected);
            checkEval(plain, ctx, xp3NameCases[i].expr,
                      xp3NameCases[i].expected);
        }
        /* fn:node-name#0 comes with XPath 3.0 */
        checkEval(level20, ctx, "node-name()", "error:XPST0017");
        checkEval(level20, ctx, "node-name(.)", "QName:r");
    }
    xp3FreeStaticContext(level20);
    xp3FreeStaticContext(plain);
    xp3FreeDynamicContext(ctx);
    xmlFreeDoc(doc);
}

/*
 * The shape of trees (F&O 3.1, 13.5 and 13.7 to 13.9): a chain of
 * elements with attributes, elements with only an attribute and with
 * nothing, and the other kinds of nodes.
 */
static const char xp3TreeDoc[] =
    "<r a='1'>"
    "<x id='x1' b='2'><x id='x2'><x id='x3'>t</x></x></x>"
    "<y id='y1' c='3'/><y id='y2'></y>"
    "text<!--c--><?p v?>"
    "</r>";

/* Evaluated with r as the context node, and $o bound to the element o
 * of another document, <o><p/></o> */
static const xp3EvalCase xp3TreeCases[] = {
    /* fn:root */
    { "root(), root(.), root(()), root(/)", "d d d" },
    { "(/, ., @a, x, x/@b, .//text(), comment(), processing-instruction()) "
      "! root()",
      "d d d d d d d d d" },
    { "root(x//x[@id = 'x3']/text()) is /, root($o) is root($o/*), "
      "root($o) is /",
      "boolean:true boolean:true boolean:false" },
    { "1 ! root()", "error:XPTY0004" },
    { "root(1)", "error:XPTY0004" },
    { "root((x, y))", "error:XPTY0004" },

    /* fn:has-children */
    { "has-children(/), has-children(), has-children(.), has-children(x), "
      "has-children(x//x[@id = 'x3'])",
      "boolean:true boolean:true boolean:true boolean:true boolean:true" },
    { "y ! has-children(), has-children(@a), has-children(x/@b)",
      "boolean:false boolean:false boolean:false boolean:false" },
    { "(text(), comment(), processing-instruction(), x//text()) ! "
      "has-children(), has-children(())",
      "boolean:false boolean:false boolean:false boolean:false "
      "boolean:false" },
    { "1 ! has-children()", "error:XPTY0004" },

    /* fn:innermost and fn:outermost */
    { "innermost(()), outermost(())", "" },
    { "innermost(x), outermost(y[2])", "e:x#x1 e:y#y2" },
    { "innermost((x, x/@b)), innermost((x/@b, x))", "a:b a:b" },
    { "outermost((x, x/@b)), outermost((x/@b, x))", "e:x#x1 e:x#x1" },
    { "innermost(reverse(.//x)), outermost(reverse(.//x))",
      "e:x#x3 e:x#x1" },
    { "let $x := .//x return (innermost(($x[2], $x, $x[1], $x[3])), "
      "outermost(($x[3], $x[2], $x[2])))",
      "e:x#x3 e:x#x2" },
    { "innermost(reverse(y)), outermost((y[2], y[1], y[2]))",
      "e:y#y1 e:y#y2 e:y#y1 e:y#y2" },
    { "innermost((., @a, x, x/@b, .//text()))", "a:a a:b t:t t:text" },
    { "outermost((., @a, x, x/@b, .//text()))", "e:r" },
    { "innermost((processing-instruction(), .//text(), y, x/@b, @a))",
      "a:a a:b t:t e:y#y1 e:y#y2 t:text p:p" },
    { "outermost((processing-instruction(), .//text(), y, x/@b, @a))",
      "a:a a:b t:t e:y#y1 e:y#y2 t:text p:p" },
    /* An attribute is no ancestor of the element after it */
    { "innermost((x//x, x/@b)), outermost((x//x, x/@b))",
      "a:b e:x#x3 a:b e:x#x2" },
    { "innermost((/, comment())), outermost((comment(), /))", "c:c d" },
    { "count(innermost(($o/*, $o, x, x/x))), "
      "innermost(($o/*, $o, x, x/x)) except ($o/*, x/x)",
      "integer:2" },
    { "count(outermost(($o/*, $o, x, x/x))), "
      "outermost(($o/*, $o, x, x/x)) except ($o, x)",
      "integer:2" },
    { "innermost(1)", "error:XPTY0004" },
    { "outermost((x, 1))", "error:XPTY0004" }
};

/* A tree without a document, a/b/c with an attribute k on b and a text
 * in c, evaluated with b as the context node */
static const xp3EvalCase xp3DetachedTreeCases[] = {
    { "root(), root(.), root(@k), root(c/text())", "e:a e:a e:a e:a" },
    { "root() is .., has-children(root()), has-children(c/text())",
      "boolean:true boolean:true boolean:false" },
    { "innermost((c, @k, ., ..)), outermost((c, @k, ., ..))",
      "a:k e:c e:a" }
};

static void
testTreeShape(void) {
    xmlDocPtr doc = parseDoc(xp3TreeDoc);
    xmlDocPtr other = parseDoc("<o><p/></o>");
    xmlNodePtr detached = xmlNewNode(NULL, BAD_CAST "a");
    xmlNodePtr middle = NULL;
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3DynamicContext *detachedCtx = xp3NewDynamicContext();
    xp3StaticContext *sctx = xp3NewStaticContext();
    xp3StaticContext *plain = xp3NewStaticContext();
    xp3StaticContext *level20 = xp3NewStaticContext();
    xp3Sequence *bound = NULL;
    xmlNodePtr otherRoot;
    size_t i;

    if (detached != NULL)
        middle = xmlNewChild(detached, NULL, BAD_CAST "b", NULL);
    if ((doc == NULL) || (other == NULL) || (middle == NULL) ||
        (xmlNewProp(middle, BAD_CAST "k", BAD_CAST "v") == NULL) ||
        (xmlNewChild(middle, NULL, BAD_CAST "c", BAD_CAST "leaf") == NULL) ||
        (ctx == NULL) || (detachedCtx == NULL) || (sctx == NULL) ||
        (plain == NULL) || (level20 == NULL) ||
        (xp3DeclareVariable(sctx, NULL, BAD_CAST "o") < 0) ||
        (xp3DeclareVariable(plain, NULL, BAD_CAST "o") < 0) ||
        (xp3SetStaticContextLanguageLevel(level20, XP3_XPATH_20) < 0) ||
        (xp3SetContextNode(ctx, xmlDocGetRootElement(doc)) < 0) ||
        (xp3SetContextNode(detachedCtx, middle) < 0)) {
        check(0, "tree shape test set up");
        goto done;
    }
    otherRoot = xmlDocGetRootElement(other);
    bound = xp3NewNodeSequence(&otherRoot, 1);
    if ((bound == NULL) ||
        (xp3BindVariable(ctx, NULL, BAD_CAST "o", bound) < 0)) {
        check(0, "tree shape variable bound");
        goto done;
    }
    plain->noOptimize = 1;
    for (i = 0; i < sizeof(xp3TreeCases) / sizeof(xp3TreeCases[0]); i++) {
        checkEval(sctx, ctx, xp3TreeCases[i].expr, xp3TreeCases[i].expected);
        checkEval(plain, ctx, xp3TreeCases[i].expr,
                  xp3TreeCases[i].expected);
    }
    for (i = 0;
         i < sizeof(xp3DetachedTreeCases) / sizeof(xp3DetachedTreeCases[0]);
         i++) {
        checkEval(sctx, detachedCtx, xp3DetachedTreeCases[i].expr,
                  xp3DetachedTreeCases[i].expected);
        checkEval(plain, detachedCtx, xp3DetachedTreeCases[i].expr,
                  xp3DetachedTreeCases[i].expected);
    }
    /* fn:root is in XPath 2.0, the others come with 3.0 */
    checkEval(level20, ctx, "root()", "d");
    checkEval(level20, ctx, "has-children(.)", "error:XPST0017");
    checkEval(level20, ctx, "innermost(.)", "error:XPST0017");
    checkEval(level20, ctx, "outermost(.)", "error:XPST0017");

done:
    xp3FreeSequence(bound);
    xp3FreeStaticContext(level20);
    xp3FreeStaticContext(plain);
    xp3FreeStaticContext(sctx);
    xp3FreeDynamicContext(detachedCtx);
    xp3FreeDynamicContext(ctx);
    xmlFreeNode(detached);
    xmlFreeDoc(other);
    xmlFreeDoc(doc);
}

/*
 * fn:path (F&O 3.1, 13.6): each kind of node, elements with names that
 * differ in the local part or the namespace, attributes in a namespace
 * and in none, a text node of several libxml2 nodes, and processing
 * instructions with different targets.
 */
static const char xp3PathDoc[] =
    "<?t a?>"
    "<r xmlns:p='urn:p' a='1' p:a='2'>"
    "<e/><p:e/><e/><f/><e xmlns='urn:d'/>"
    "x<!--c-->a<![CDATA[b]]>c<g>y</g>z"
    "<!--d--><?t v?><?u v?><?t w?>"
    "</r>"
    "<!--e-->";

/* Evaluated with r as the context node, after an element h is added
 * to it with a text node, a character reference that XDM doesn't have
 * and another text node, then an element i and a third text node */
static const xp3EvalCase xp3PathCases[] = {
    { "path(/), path(/processing-instruction()), path(/comment())",
      "string:/ string:/processing-instruction(t)[1] string:/comment()[1]" },
    { "path(.), path(e[1]), path(e[2])",
      "string:/Q{}r[1] string:/Q{}r[1]/Q{}e[1] string:/Q{}r[1]/Q{}e[2]" },
    { "path(Q{urn:p}e), path(f), path(Q{urn:d}e)",
      "string:/Q{}r[1]/Q{urn:p}e[1] string:/Q{}r[1]/Q{}f[1] "
      "string:/Q{}r[1]/Q{urn:d}e[1]" },
    { "path(@a), path(@Q{urn:p}a)",
      "string:/Q{}r[1]/@a string:/Q{}r[1]/@Q{urn:p}a" },
    /* a, the CDATA section b and c are one text node */
    { "text() ! path(), path(g/text())",
      "string:/Q{}r[1]/text()[1] string:/Q{}r[1]/text()[2] "
      "string:/Q{}r[1]/text()[3] string:/Q{}r[1]/Q{}g[1]/text()[1]" },
    { "comment() ! path()",
      "string:/Q{}r[1]/comment()[1] string:/Q{}r[1]/comment()[2]" },
    { "processing-instruction() ! path()",
      "string:/Q{}r[1]/processing-instruction(t)[1] "
      "string:/Q{}r[1]/processing-instruction(u)[1] "
      "string:/Q{}r[1]/processing-instruction(t)[2]" },
    /* The character reference is skipped, so a and b are one text */
    { "count(h/text()), h/text() ! path()",
      "integer:2 string:/Q{}r[1]/Q{}h[1]/text()[1] "
      "string:/Q{}r[1]/Q{}h[1]/text()[2]" },
    { "path(()), count(path(())), path(.) instance of xs:string",
      "integer:0 boolean:true" },

    /* The context item for the form without an argument */
    { "path(), (e[2], @a, g/text()) ! path()",
      "string:/Q{}r[1] string:/Q{}r[1]/Q{}e[2] string:/Q{}r[1]/@a "
      "string:/Q{}r[1]/Q{}g[1]/text()[1]" },
    { "/ ! path()", "string:/" },
    { "1 ! path()", "error:XPTY0004" },
    { "path(1)", "error:XPTY0004" },
    { "path((e, f))", "error:XPTY0004" }
};

/* The first example of 13.6, evaluated with its document node as the
 * context node */
static const char xp3PathSpecDoc[] =
    "<p xmlns=\"http://example.com/one\" xml:lang=\"de\" "
    "author=\"Friedrich von Schiller\">\n"
    "Freude, sch\xc3\xb6ner G\xc3\xb6tterfunken,<br/>\n"
    "Tochter aus Elysium,<br/>\n"
    "Wir betreten feuertrunken,<br/>\n"
    "Himmlische, dein Heiligtum.</p>";

static const xp3EvalCase xp3PathSpecCases[] = {
    { "path(.)", "string:/" },
    { "path(*:p)", "string:/Q{http://example.com/one}p[1]" },
    { "path(*:p/@xml:lang)",
      "string:/Q{http://example.com/one}p[1]"
      "/@Q{http://www.w3.org/XML/1998/namespace}lang" },
    { "path(*:p/@author)",
      "string:/Q{http://example.com/one}p[1]/@author" },
    { "path(*:p/*:br[2])",
      "string:/Q{http://example.com/one}p[1]"
      "/Q{http://example.com/one}br[2]" },
    { "path(//text()[starts-with(normalize-space(), 'Tochter')])",
      "string:/Q{http://example.com/one}p[1]/text()[2]" }
};

/* The second example of 13.6, a tree without a document node,
 * evaluated with its root element as the context node */
static const char xp3PathEmployeeDoc[] =
    "<employee xml:id=\"ID21256\">"
    "<empnr>E21256</empnr><first>John</first><last>Brown</last>"
    "</employee>";

#define FN_ROOT "Q{http://www.w3.org/2005/xpath-functions}root()"

static const xp3EvalCase xp3PathEmployeeCases[] = {
    { "path(.), path()", "string:" FN_ROOT " string:" FN_ROOT },
    { "path(@xml:id)",
      "string:" FN_ROOT "/@Q{http://www.w3.org/XML/1998/namespace}id" },
    { "path(empnr), path(last/text())",
      "string:" FN_ROOT "/Q{}empnr[1] "
      "string:" FN_ROOT "/Q{}last[1]/text()[1]" }
};

/* The children of h in xp3PathCases */
static int
addPathChildren(xmlDocPtr doc, xmlNodePtr h) {
    xmlNodePtr children[5];
    size_t i;

    children[0] = xmlNewDocText(doc, BAD_CAST "a");
    children[1] = xmlNewCharRef(doc, BAD_CAST "#66");
    children[2] = xmlNewDocText(doc, BAD_CAST "b");
    children[3] = xmlNewDocNode(doc, NULL, BAD_CAST "i", NULL);
    children[4] = xmlNewDocText(doc, BAD_CAST "c");
    for (i = 0; i < 5; i++) {
        if (children[i] == NULL)
            return(-1);
        xmlAddChild(h, children[i]);
    }
    return(0);
}

/* Each case evaluated optimized and not */
static void
checkPathCases(const xp3StaticContext *sctx, const xp3StaticContext *plain,
               xp3DynamicContext *ctx, const xp3EvalCase *cases,
               size_t count) {
    size_t i;

    for (i = 0; i < count; i++) {
        checkEval(sctx, ctx, cases[i].expr, cases[i].expected);
        checkEval(plain, ctx, cases[i].expr, cases[i].expected);
    }
}

static void
testPath(void) {
    xmlDocPtr doc = parseDoc(xp3PathDoc);
    xmlDocPtr spec = parseDoc(xp3PathSpecDoc);
    xmlDocPtr employeeDoc = parseDoc(xp3PathEmployeeDoc);
    xmlNodePtr employee = NULL;
    xmlNodePtr text = xmlNewText(BAD_CAST "fred");
    xmlAttrPtr attr = xmlNewProp(NULL, BAD_CAST "name", BAD_CAST "fred");
    xmlNodePtr h = NULL;
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3StaticContext *sctx = xp3NewStaticContext();
    xp3StaticContext *plain = xp3NewStaticContext();
    xp3StaticContext *level20 = xp3NewStaticContext();

    if (doc != NULL)
        h = xmlNewChild(xmlDocGetRootElement(doc), NULL, BAD_CAST "h",
                        NULL);
    if (employeeDoc != NULL) {
        /* Unlinked, it keeps the document's xml namespace */
        employee = xmlDocGetRootElement(employeeDoc);
        xmlUnlinkNode(employee);
    }
    if ((h == NULL) || (spec == NULL) || (employee == NULL) ||
        (text == NULL) || (attr == NULL) ||
        (addPathChildren(doc, h) < 0) ||
        (ctx == NULL) || (sctx == NULL) || (plain == NULL) ||
        (level20 == NULL) ||
        (xp3SetStaticContextLanguageLevel(level20, XP3_XPATH_20) < 0)) {
        check(0, "path test set up");
        goto done;
    }
    plain->noOptimize = 1;

    check(xp3SetContextNode(ctx, xmlDocGetRootElement(doc)) == 0,
          "path context node set");
    checkPathCases(sctx, plain, ctx, xp3PathCases,
                   sizeof(xp3PathCases) / sizeof(xp3PathCases[0]));
    /* fn:path comes with XPath 3.0 */
    checkEval(level20, ctx, "path()", "error:XPST0017");
    checkEval(level20, ctx, "path(.)", "error:XPST0017");

    check(xp3SetContextNode(ctx, (xmlNodePtr) spec) == 0,
          "path example document set");
    checkPathCases(sctx, plain, ctx, xp3PathSpecCases,
                   sizeof(xp3PathSpecCases) / sizeof(xp3PathSpecCases[0]));

    check(xp3SetContextNode(ctx, employee) == 0, "path example tree set");
    checkPathCases(sctx, plain, ctx, xp3PathEmployeeCases,
                   sizeof(xp3PathEmployeeCases) /
                   sizeof(xp3PathEmployeeCases[0]));

    /* A text node and an attribute without a parent are roots */
    check(xp3SetContextNode(ctx, text) == 0, "parentless text set");
    checkEval(sctx, ctx, "path()", "string:" FN_ROOT);
    checkEval(plain, ctx, "path()", "string:" FN_ROOT);
    check(xp3SetContextNode(ctx, (xmlNodePtr) attr) == 0,
          "parentless attribute set");
    checkEval(sctx, ctx, "path()", "string:" FN_ROOT);
    checkEval(plain, ctx, "path()", "string:" FN_ROOT);

done:
    xp3FreeStaticContext(level20);
    xp3FreeStaticContext(plain);
    xp3FreeStaticContext(sctx);
    xp3FreeDynamicContext(ctx);
    xmlFreeProp(attr);
    xmlFreeNode(text);
    xmlFreeNode(employee);
    xmlFreeDoc(employeeDoc);
    xmlFreeDoc(spec);
    xmlFreeDoc(doc);
}

/*
 * The namespaces of elements and the language of nodes (F&O 3.1,
 * 10.2.5, 10.2.6 and 13.4): a default namespace, a prefix bound again
 * nearer, the default namespace undeclared, and xml:lang given again
 * nearer, also as "". The elements are in urn:d except f.
 */
static const char xp3NamespaceDoc[] =
    "<r xmlns='urn:d' xmlns:p='urn:p' xml:lang='en-GB'>"
    "<e xmlns:p='urn:q' xml:lang='DE'>"
    "<f xmlns='' xmlns:s='urn:s' a='1'>text<!--c--></f>"
    "</e>"
    "<g xml:lang=''><h/></g>"
    "<i xml:lang='-x'/>"
    "<j xml:lang='\xc3\x89'/>"
    "<!--c-->"
    "</r>";

#define XML_NS "http://www.w3.org/XML/1998/namespace"

/* Evaluated with r as the context node */
static const xp3EvalCase xp3NamespaceCases[] = {
    /* fn:in-scope-prefixes: the nearest element's first, xml last */
    { "in-scope-prefixes(.)", "string: string:p string:xml" },
    { "in-scope-prefixes(*:e)", "string:p string: string:xml" },
    { "in-scope-prefixes(*:e/f)", "string:s string:p string:xml" },
    { "in-scope-prefixes(*:g/*:h), in-scope-prefixes(.) instance of "
      "xs:string+",
      "string: string:p string:xml boolean:true" },
    { "in-scope-prefixes(@xml:lang)", "error:XPTY0004" },
    { "in-scope-prefixes(())", "error:XPTY0004" },
    { "in-scope-prefixes(comment())", "error:XPTY0004" },

    /* fn:namespace-uri-for-prefix */
    { "namespace-uri-for-prefix('p', .), namespace-uri-for-prefix('p', *:e), "
      "namespace-uri-for-prefix('p', *:e/f)",
      "anyURI:urn:p anyURI:urn:q anyURI:urn:q" },
    { "namespace-uri-for-prefix('', .), namespace-uri-for-prefix((), *:e), "
      "namespace-uri-for-prefix('s', *:e/f)",
      "anyURI:urn:d anyURI:urn:d anyURI:urn:s" },
    { "count(namespace-uri-for-prefix('', *:e/f)), "
      "count(namespace-uri-for-prefix((), *:e/f)), "
      "count(namespace-uri-for-prefix('s', .)), "
      "count(namespace-uri-for-prefix('xmlns', .))",
      "integer:0 integer:0 integer:0 integer:0" },
    { "namespace-uri-for-prefix('xml', *:e/f), "
      "namespace-uri-for-prefix('p', .) instance of xs:anyURI",
      "anyURI:" XML_NS " boolean:true" },
    { "namespace-uri-for-prefix('p', @xml:lang)", "error:XPTY0004" },
    { "namespace-uri-for-prefix('p', ())", "error:XPTY0004" },
    { "namespace-uri-for-prefix(1, .)", "error:XPTY0004" },

    /* fn:lang: equal, or the part before a "-", ignoring case */
    { "lang('en', .), lang('EN', .), lang('en-gb', .), lang('En-GB', .)",
      "boolean:true boolean:true boolean:true boolean:true" },
    { "lang('en-G', .), lang('e', .), lang('', .), lang((), .), "
      "lang('en-GB-x', .)",
      "boolean:false boolean:false boolean:false boolean:false "
      "boolean:false" },
    /* The nearest xml:lang counts, also when it is "" */
    { "lang('de', *:e), lang('en', *:e), lang('d', *:e)",
      "boolean:true boolean:false boolean:false" },
    { "lang('en', *:g), lang('', *:g), lang('', *:g/*:h), "
      "lang((), *:g/*:h)",
      "boolean:false boolean:true boolean:true boolean:true" },
    { "lang('', *:i), lang('-x', *:i), lang('-', *:i), lang('x', *:i)",
      "boolean:true boolean:true boolean:false boolean:false" },
    /* Case is folded for ASCII letters only */
    { "lang('\xc3\x89', *:j), lang('\xc3\xa9', *:j)",
      "boolean:true boolean:false" },
    /* An attribute starts at its element, other nodes at their parent */
    { "lang('de', *:e/f), lang('de', *:e/f/@a), lang('de', *:e/f/text()), "
      "lang('de', *:e/f/comment()), lang('de', *:e/@xml:lang)",
      "boolean:true boolean:true boolean:true boolean:true boolean:true" },
    { "lang('en', comment()), lang('en', @xml:lang), lang('en', /), "
      "lang('', /)",
      "boolean:true boolean:true boolean:false boolean:false" },
    { "lang('en', ())", "error:XPTY0004" },
    { "lang('en', 1)", "error:XPTY0004" },
    { "lang(1)", "error:XPTY0004" },

    /* The context item for fn:lang#1 */
    { "lang('en'), *:e ! lang('de'), (*:e/f/@a, *:g) ! lang('de')",
      "boolean:true boolean:true boolean:true boolean:false" },
    { "/ ! lang('en')", "boolean:false" },
    { "1 ! lang('en')", "error:XPTY0004" },

    /* A reference to fn:lang#1, or its partial application, captures
     * the focus where it is made (XPath 3.1, 3.1.5.1 and 3.1.6): the
     * call reads the node that was the context item then */
    { "let $f := *:e ! lang#1 return $f('de'), "
      "let $f := *:e ! lang(?) return (*:g ! $f('de'), $f('en'))",
      "boolean:true boolean:true boolean:false" },
    { "let $f := lang#1 return *:e ! $f('de')", "boolean:false" },
    { "(., *:e) ! lang(?) ! .('de')", "boolean:false boolean:true" },
    /* The focus is absent in an inline function, so a reference made
     * there captures none */
    { "function() { lang#1 }()('en')", "error:XPDY0002" },
    { "function() { lang(?) }()('en')", "error:XPDY0002" },
    /* fn:lang#2 takes its node, and captures nothing */
    { "let $f := lang#2 return *:e ! $f('en', .)", "boolean:false" }
};

/* Evaluated with a as the context node, after a declaration of xml
 * and an undeclaration of p on b are added to <a xmlns:p='urn:p'
 * xmlns:q='urn:q'><b><c/></b></a> */
static const xp3EvalCase xp3DeclaredCases[] = {
    { "in-scope-prefixes(.), in-scope-prefixes(b)",
      "string:p string:q string:xml string:q string:xml" },
    { "count(namespace-uri-for-prefix('p', b/c)), "
      "namespace-uri-for-prefix('p', .), namespace-uri-for-prefix('xml', .)",
      "integer:0 anyURI:urn:p anyURI:" XML_NS }
};

/* Add a namespace declaration to an element as it is, also those that
 * xmlNewNs() refuses in some versions of libxml2 */
static int
addDeclaration(xmlNodePtr element, const char *href, const char *prefix) {
    xmlNsPtr ns = xmlMalloc(sizeof(xmlNs));
    xmlNsPtr *last = &element->nsDef;

    if (ns == NULL)
        return(-1);
    memset(ns, 0, sizeof(xmlNs));
    ns->type = XML_NAMESPACE_DECL;
    ns->href = xmlStrdup(BAD_CAST href);
    ns->prefix = xmlStrdup(BAD_CAST prefix);
    while (*last != NULL)
        last = &(*last)->next;
    *last = ns;
    if ((ns->href == NULL) || (ns->prefix == NULL))
        return(-1);
    return(0);
}

static void
testNamespaces(void) {
    xmlDocPtr doc = parseDoc(xp3NamespaceDoc);
    xmlDocPtr declared = parseDoc("<a xmlns:p='urn:p' xmlns:q='urn:q'>"
                                  "<b><c/></b></a>");
    xmlNodePtr detached = xmlNewNode(NULL, BAD_CAST "a");
    xmlNodePtr root = NULL;
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3StaticContext *sctx = xp3NewStaticContext();
    xp3StaticContext *plain = xp3NewStaticContext();
    xp3StaticContext *level20 = xp3NewStaticContext();

    if (declared != NULL)
        root = xmlDocGetRootElement(declared);
    if ((doc == NULL) || (root == NULL) || (detached == NULL) ||
        (addDeclaration(root, XML_NS, "xml") < 0) ||
        (addDeclaration(root->children, "", "p") < 0) ||
        (ctx == NULL) || (sctx == NULL) || (plain == NULL) ||
        (level20 == NULL) ||
        (xp3SetStaticContextLanguageLevel(level20, XP3_XPATH_20) < 0)) {
        check(0, "namespace test set up");
        goto done;
    }
    plain->noOptimize = 1;

    check(xp3SetContextNode(ctx, xmlDocGetRootElement(doc)) == 0,
          "namespace context node set");
    checkPathCases(sctx, plain, ctx, xp3NamespaceCases,
                   sizeof(xp3NamespaceCases) /
                   sizeof(xp3NamespaceCases[0]));
    /* All three are in XPath 2.0 */
    checkEval(level20, ctx, "lang('en'), in-scope-prefixes(.)[last()], "
              "namespace-uri-for-prefix('p', .)",
              "boolean:true string:xml anyURI:urn:p");

    check(xp3SetContextNode(ctx, root) == 0, "declarations set");
    checkPathCases(sctx, plain, ctx, xp3DeclaredCases,
                   sizeof(xp3DeclaredCases) / sizeof(xp3DeclaredCases[0]));

    /* An element without a document still has xml */
    check(xp3SetContextNode(ctx, detached) == 0, "detached element set");
    checkEval(sctx, ctx, "in-scope-prefixes(.), lang('en')",
              "string:xml boolean:false");

done:
    xp3FreeStaticContext(level20);
    xp3FreeStaticContext(plain);
    xp3FreeStaticContext(sctx);
    xp3FreeDynamicContext(ctx);
    xmlFreeNode(detached);
    xmlFreeDoc(declared);
    xmlFreeDoc(doc);
}

/*
 * Base and document URIs (F&O 3.1, 2.5 and 2.6), in a document read
 * from URI_DOC: a relative xml:base resolved against the document, one
 * below it resolved against that, and an absolute one that overrides
 * both. No xml:base has dot segments, which libxml2 versions resolve
 * differently.
 */
#define URI_DOC "http://example.org/dir/doc.xml"
#define URI_SUB "http://example.org/dir/sub/"

static const char xp3UriDoc[] =
    "<r a='1' xml:base='sub/'>"
    "<e xml:base='x/y.xml' b='2'>text<!--c--><?p v?></e>"
    "<f xml:base='http://example.com/abs/'><g xml:base='rel/'/></f>"
    "<h/>"
    "</r>";

/* Evaluated with r as the context node */
static const xp3EvalCase xp3UriCases[] = {
    /* fn:base-uri: the document, then the xml:base chain */
    { "base-uri(/), base-uri(.), base-uri(e)",
      "anyURI:" URI_DOC " anyURI:" URI_SUB " anyURI:" URI_SUB "x/y.xml" },
    { "base-uri(f), base-uri(f/g)",
      "anyURI:http://example.com/abs/ anyURI:http://example.com/abs/rel/" },
    /* Other nodes have the base URI of their parent */
    { "(e/@b, e/text(), e/comment(), e/processing-instruction()) ! "
      "base-uri(.)",
      "anyURI:" URI_SUB "x/y.xml anyURI:" URI_SUB "x/y.xml "
      "anyURI:" URI_SUB "x/y.xml anyURI:" URI_SUB "x/y.xml" },
    { "base-uri(@a), base-uri(h)", "anyURI:" URI_SUB " anyURI:" URI_SUB },
    { "count(base-uri(())), base-uri(.) instance of xs:anyURI",
      "integer:0 boolean:true" },

    /* fn:document-uri: document nodes only */
    { "document-uri(/), document-uri(/) instance of xs:anyURI",
      "anyURI:" URI_DOC " boolean:true" },
    { "count(document-uri(.)), count(document-uri(@a)), "
      "count(document-uri(e/text())), count(document-uri(()))",
      "integer:0 integer:0 integer:0 integer:0" },

    /* The context item for the forms without an argument */
    { "base-uri(), e ! base-uri(), / ! base-uri()",
      "anyURI:" URI_SUB " anyURI:" URI_SUB "x/y.xml anyURI:" URI_DOC },
    { "/ ! document-uri(), count(document-uri())",
      "anyURI:" URI_DOC " integer:0" },
    { "1 ! base-uri()", "error:XPTY0004" },
    { "1 ! document-uri()", "error:XPTY0004" },
    { "base-uri(1)", "error:XPTY0004" },
    { "document-uri('a')", "error:XPTY0004" }
};

static void
testUris(void) {
    const char *noUrlXml = "<r xml:base='sub/'><e/></r>";
    xmlDocPtr doc = xmlReadMemory(xp3UriDoc, (int) strlen(xp3UriDoc),
                                  URI_DOC, NULL, 0);
    xmlDocPtr noUrl = xmlReadMemory(noUrlXml, (int) strlen(noUrlXml), NULL,
                                    NULL, 0);
    xmlNodePtr detached = xmlNewNode(NULL, BAD_CAST "a");
    xmlNodePtr text = xmlNewText(BAD_CAST "t");
    xmlNodePtr owned = NULL;
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3StaticContext *sctx = xp3NewStaticContext();
    xp3StaticContext *plain = xp3NewStaticContext();
    xp3StaticContext *level20 = xp3NewStaticContext();

    if (doc != NULL)
        owned = xmlNewDocNode(doc, NULL, BAD_CAST "o", NULL);
    if ((doc == NULL) || (noUrl == NULL) || (detached == NULL) ||
        (text == NULL) || (owned == NULL) || (ctx == NULL) ||
        (sctx == NULL) || (plain == NULL) || (level20 == NULL) ||
        (xp3SetStaticContextLanguageLevel(level20, XP3_XPATH_20) < 0)) {
        check(0, "URI test set up");
        goto done;
    }
    plain->noOptimize = 1;

    check(xp3SetContextNode(ctx, xmlDocGetRootElement(doc)) == 0,
          "URI context node set");
    checkPathCases(sctx, plain, ctx, xp3UriCases,
                   sizeof(xp3UriCases) / sizeof(xp3UriCases[0]));
    /* fn:document-uri#0 comes with XPath 3.0 */
    checkEval(level20, ctx, "base-uri(), base-uri(e), document-uri(/)",
              "anyURI:" URI_SUB " anyURI:" URI_SUB "x/y.xml "
              "anyURI:" URI_DOC);
    checkEval(level20, ctx, "document-uri()", "error:XPST0017");

    /* Without a URL, the document has neither, and xml:base stays
     * relative */
    check(xp3SetContextNode(ctx, (xmlNodePtr) noUrl) == 0,
          "document without a URL set");
    checkEval(sctx, ctx, "count(base-uri()), count(document-uri()), "
              "base-uri(r), base-uri(r/e)",
              "integer:0 integer:0 anyURI:sub/ anyURI:sub/");

    /* Without a parent or a document, there is no base */
    check(xp3SetContextNode(ctx, detached) == 0, "detached element set");
    checkEval(sctx, ctx, "count(base-uri()), count(document-uri())",
              "integer:0 integer:0");
    check(xp3SetContextNode(ctx, text) == 0, "detached text set");
    checkEval(sctx, ctx, "count(base-uri()), count(document-uri())",
              "integer:0 integer:0");
    /* An element without a parent has the URL of the document that
     * owns it, as libxml2 gives it */
    check(xp3SetContextNode(ctx, owned) == 0, "unlinked element set");
    checkEval(sctx, ctx, "base-uri(), count(document-uri())",
              "anyURI:" URI_DOC " integer:0");

done:
    xp3FreeStaticContext(level20);
    xp3FreeStaticContext(plain);
    xp3FreeStaticContext(sctx);
    xp3FreeDynamicContext(ctx);
    xmlFreeNode(owned);
    xmlFreeNode(text);
    xmlFreeNode(detached);
    xmlFreeDoc(noUrl);
    xmlFreeDoc(doc);
}

/*
 * fn:generate-id (F&O 3.1, 14.5.4): a text node of three libxml2
 * nodes, attributes and the other kinds of nodes. The ids are the
 * positions in document order from 1: / is id1, r id2, @a id3, e id4,
 * @b id5, the text id6, the comment id7, the PI id8 and f id9.
 */
static const char xp3IdDoc[] =
    "<r a='1'><e b='2'>a<![CDATA[b]]>c</e><!--c--><?p v?><f/></r>";

/* Evaluated with r as the context node */
static const xp3EvalCase xp3IdCases[] = {
    { "generate-id(/), generate-id(.), generate-id(@a), generate-id(e)",
      "string:id1 string:id2 string:id3 string:id4" },
    /* The same node the same id, whatever order the calls come in */
    { "generate-id(e), generate-id(.), generate-id(e)",
      "string:id4 string:id2 string:id4" },
    { "(f, e/@b, ., e/text(), f) ! generate-id(.)",
      "string:id9 string:id5 string:id2 string:id6 string:id9" },
    /* A text node by any path is the same node */
    { "generate-id(e/text()) eq generate-id(e/node()[1]), "
      "generate-id(e/text()) eq generate-id((//text())[1])",
      "boolean:true boolean:true" },
    /* An attribute is not its element */
    { "generate-id(@a) eq generate-id(.), generate-id(e/@b) eq generate-id(e)",
      "boolean:false boolean:false" },
    /* Different nodes, different ids */
    { "let $n := (/, //node(), //@*) "
      "return count($n) eq count(distinct-values($n ! generate-id(.)))",
      "boolean:true" },
    { "generate-id(()), generate-id(.) instance of xs:string",
      "string: boolean:true" },

    /* The context item for the form without an argument */
    { "generate-id(), generate-id() eq generate-id(.), "
      "(e, comment(), /) ! generate-id()",
      "string:id2 boolean:true string:id4 string:id7 string:id1" },
    { "1 ! generate-id()", "error:XPTY0004" },
    { "generate-id(1)", "error:XPTY0004" },
    /* A reference made with e as the context item calls it on e */
    { "let $f := e ! generate-id#0 return ($f(), f ! $f())",
      "string:id4 string:id4" }
};

/*
 * Evaluated with the document as the context node, in
 * <r><a id='1'><a id='2'/></a><a id='3'/></r>: the //a rewrite visits
 * the a elements in another order, and pruning skips the call on r, so
 * ids numbered in the order of the calls would differ when optimized.
 * In document order, a#1 is id3 and a#2 id5.
 */
static const xp3EvalCase xp3IdOptimizedCases[] = {
    { "//a[generate-id() = 'id5']/string(@id)", "string:2" },
    { "(generate-id(r) = '' and 0, generate-id(r/a[1]))",
      "boolean:false string:id3" }
};

/* Whether an id is an ASCII name, [A-Za-z][A-Za-z0-9]*, as F&O 3.1,
 * 14.5.4 requires */
static int
isAsciiName(const xmlChar *id) {
    size_t i;

    if ((id == NULL) || (id[0] == 0))
        return(0);
    for (i = 0; id[i] != 0; i++) {
        int letter = ((id[i] >= 'A') && (id[i] <= 'Z')) ||
                     ((id[i] >= 'a') && (id[i] <= 'z'));
        int digit = (id[i] >= '0') && (id[i] <= '9');

        if (letter)
            continue;
        if (i == 0)
            return(0);
        if (!digit)
            return(0);
    }
    return(1);
}

/* The ids of every node but the document, r to f, are id2 to id9 in
 * each evaluation of the unchanged document */
static void
checkIdsAgain(const xp3StaticContext *sctx, xp3DynamicContext *ctx) {
    xp3Expr *expr = xp3Compile(sctx, BAD_CAST "(//node() | //@*) ! "
                               "generate-id(.)", NULL);
    xp3Sequence *ids;
    size_t i;
    size_t j;

    check(expr != NULL, "generate-id expression compiled");
    for (i = 0; (expr != NULL) && (i < 2); i++) {
        ids = xp3Evaluate(expr, ctx, NULL);
        check((ids != NULL) && (xp3SequenceLength(ids) == 8),
              "an id for each node");
        for (j = 0; (ids != NULL) && (j < xp3SequenceLength(ids)); j++) {
            xmlChar *id = xp3SequenceStringValue(ids, j);
            char expected[32];

            snprintf(expected, sizeof(expected), "id%lu",
                     (unsigned long) j + 2);
            check(isAsciiName(id), "an id is an ASCII name");
            check(xmlStrEqual(id, BAD_CAST expected),
                  "an unchanged document gets the same ids again");
            xmlFree(id);
        }
        xp3FreeSequence(ids);
    }
    xp3FreeExpr(expr);
}

static void
testGenerateId(void) {
    xmlDocPtr doc = parseDoc(xp3IdDoc);
    xmlDocPtr nested = parseDoc("<r><a id='1'><a id='2'/></a><a id='3'/>"
                                "</r>");
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3StaticContext *sctx = xp3NewStaticContext();
    xp3StaticContext *plain = xp3NewStaticContext();
    xp3StaticContext *level20 = xp3NewStaticContext();
    xp3Sequence *bound = NULL;
    xmlNodePtr root = NULL;
    xmlNodePtr cdata;

    if (doc != NULL)
        root = xmlDocGetRootElement(doc);
    if ((root == NULL) || (nested == NULL) || (ctx == NULL) ||
        (sctx == NULL) || (plain == NULL) || (level20 == NULL) ||
        (xp3SetStaticContextLanguageLevel(level20, XP3_XPATH_20) < 0) ||
        (xp3DeclareVariable(sctx, NULL, BAD_CAST "v") < 0) ||
        (xp3DeclareVariable(plain, NULL, BAD_CAST "v") < 0)) {
        check(0, "generate-id test set up");
        goto done;
    }
    plain->noOptimize = 1;

    /* The CDATA section in the middle of the text run of e */
    cdata = root->children->children->next;
    bound = xp3NewNodeSequence(&cdata, 1);
    if ((bound == NULL) ||
        (xp3BindVariable(ctx, NULL, BAD_CAST "v", bound) < 0) ||
        (xp3SetContextNode(ctx, root) < 0)) {
        check(0, "generate-id context set");
        goto done;
    }
    checkPathCases(sctx, plain, ctx, xp3IdCases,
                   sizeof(xp3IdCases) / sizeof(xp3IdCases[0]));
    checkEval(sctx, ctx, "generate-id($v), generate-id($v) eq "
              "generate-id(e/text())", "string:id6 boolean:true");
    checkEval(plain, ctx, "generate-id($v), generate-id($v) eq "
              "generate-id(e/text())", "string:id6 boolean:true");
    checkEval(level20, ctx, "generate-id(.)", "error:XPST0017");
    checkIdsAgain(sctx, ctx);
    checkIdsAgain(plain, ctx);

    check(xp3SetContextNode(ctx, (xmlNodePtr) nested) == 0,
          "nested document set");
    checkPathCases(sctx, plain, ctx, xp3IdOptimizedCases,
                   sizeof(xp3IdOptimizedCases) /
                   sizeof(xp3IdOptimizedCases[0]));

done:
    xp3FreeSequence(bound);
    xp3FreeStaticContext(level20);
    xp3FreeStaticContext(plain);
    xp3FreeStaticContext(sctx);
    xp3FreeDynamicContext(ctx);
    xmlFreeDoc(nested);
    xmlFreeDoc(doc);
}

/* A document of one chain of elements, the innermost with a text */
static xmlDocPtr
chainDoc(int depth, const char *leaf) {
    xmlDocPtr doc = xmlNewDoc(BAD_CAST "1.0");
    xmlNodePtr cur;
    int i;

    if (doc == NULL)
        return(NULL);
    cur = xmlNewDocNode(doc, NULL, BAD_CAST "a", NULL);
    xmlDocSetRootElement(doc, cur);
    for (i = 1; (cur != NULL) && (i < depth); i++)
        cur = xmlNewChild(cur, NULL, BAD_CAST "a", NULL);
    if ((cur == NULL) ||
        (xmlNewChild(cur, NULL, BAD_CAST "b", BAD_CAST leaf) == NULL)) {
        xmlFreeDoc(doc);
        return(NULL);
    }
    return(doc);
}

/* fn:deep-equal walks trees without recursion, so depth needs no
 * stack */
static void
testDeepTrees(void) {
    xmlDocPtr doc = chainDoc(100000, "leaf");
    xmlDocPtr same = chainDoc(100000, "leaf");
    xmlDocPtr other = chainDoc(100000, "other");
    xp3StaticContext *sctx = xp3NewStaticContext();
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3Sequence *bound[2] = { NULL, NULL };
    xmlNodePtr root;

    if ((doc == NULL) || (same == NULL) || (other == NULL) ||
        (sctx == NULL) || (ctx == NULL) ||
        (xp3DeclareVariable(sctx, NULL, BAD_CAST "v") < 0) ||
        (xp3SetContextNode(ctx, xmlDocGetRootElement(doc)) < 0)) {
        check(0, "deep trees set up");
        goto done;
    }
    root = xmlDocGetRootElement(same);
    bound[0] = xp3NewNodeSequence(&root, 1);
    root = xmlDocGetRootElement(other);
    bound[1] = xp3NewNodeSequence(&root, 1);
    if ((bound[0] == NULL) || (bound[1] == NULL) ||
        (xp3BindVariable(ctx, NULL, BAD_CAST "v", bound[0]) < 0)) {
        check(0, "deep trees bound");
        goto done;
    }
    checkEval(sctx, ctx, "deep-equal(., $v), deep-equal(/, $v/..)",
              "boolean:true boolean:true");
    if (xp3BindVariable(ctx, NULL, BAD_CAST "v", bound[1]) < 0)
        check(0, "deep tree rebound");
    else
        checkEval(sctx, ctx, "deep-equal(., $v)", "boolean:false");

done:
    xp3FreeSequence(bound[0]);
    xp3FreeSequence(bound[1]);
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(sctx);
    xmlFreeDoc(doc);
    xmlFreeDoc(same);
    xmlFreeDoc(other);
}

/*
 * fn:innermost and fn:outermost count a step per parent they visit. On
 * a chain, outermost walks from each node up to the top, while
 * innermost only walks to the parent of the next node.
 */
static void
testTreeShapeSteps(void) {
    xmlDocPtr doc = chainDoc(1000, "leaf");
    xp3DynamicContext *ctx = xp3NewDynamicContext();

    if ((doc == NULL) || (ctx == NULL) ||
        (xp3SetContextNode(ctx, (xmlNodePtr) doc) < 0)) {
        check(0, "tree shape step test set up");
    } else {
        checkEval(NULL, ctx, "outermost(//*)", "e:a");
        xp3SetMaxSteps(ctx, 100000);
        checkEval(NULL, ctx, "count(//*)", "integer:1001");
        checkEval(NULL, ctx, "innermost(//*)", "e:b");
        checkEval(NULL, ctx, "count(outermost(//*))", "error:XPDY0130");
    }
    xp3FreeDynamicContext(ctx);
    xmlFreeDoc(doc);
}

/*
 * fn:path counts a step per ancestor and per preceding sibling it
 * visits: on a chain the path of each node costs its depth, and among
 * siblings of the same name its position.
 */
static void
testPathSteps(void) {
    xmlDocPtr chain = chainDoc(1000, "leaf");
    xmlDocPtr wide = parseDoc("<r/>");
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xmlNodePtr root = NULL;
    int i;

    if (wide != NULL)
        root = xmlDocGetRootElement(wide);
    for (i = 0; (root != NULL) && (i < 1000); i++) {
        if (xmlNewChild(root, NULL, BAD_CAST "a", NULL) == NULL)
            root = NULL;
    }
    if ((chain == NULL) || (root == NULL) || (ctx == NULL)) {
        check(0, "path step test set up");
        goto done;
    }

    check(xp3SetContextNode(ctx, (xmlNodePtr) chain) == 0,
          "chain set as the context");
    checkEval(NULL, ctx, "count(//* ! path())", "integer:1001");
    xp3SetMaxSteps(ctx, 100000);
    checkEval(NULL, ctx, "count(//*)", "integer:1001");
    /* 1,000 steps of "/Q{}a[1]" and one of "/Q{}b[1]" */
    checkEval(NULL, ctx, "string-length(path(//b))", "integer:8008");
    checkEval(NULL, ctx, "count(//* ! path())", "error:XPDY0130");

    xp3SetMaxSteps(ctx, 0);
    check(xp3SetContextNode(ctx, (xmlNodePtr) wide) == 0,
          "siblings set as the context");
    checkEval(NULL, ctx, "count(r/a ! path())", "integer:1000");
    xp3SetMaxSteps(ctx, 100000);
    checkEval(NULL, ctx, "count(r/a)", "integer:1000");
    checkEval(NULL, ctx, "path(r/a[last()])", "string:/Q{}r[1]/Q{}a[1000]");
    checkEval(NULL, ctx, "count(r/a ! path())", "error:XPDY0130");

done:
    xp3FreeDynamicContext(ctx);
    xmlFreeDoc(wide);
    xmlFreeDoc(chain);
}

/*
 * The namespace functions and fn:lang count a step per ancestor and per
 * declaration they visit: on a chain with the declaration and xml:lang
 * at the top, each node costs its depth. fn:in-scope-prefixes walks up
 * again for each declaration, so many declarations on one element cost
 * their number squared.
 */
static void
testNamespaceSteps(void) {
    xmlDocPtr chain = chainDoc(1000, "leaf");
    xmlDocPtr wide = parseDoc("<r/>");
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xmlNodePtr top = NULL;
    xmlNodePtr root = NULL;
    char name[32];
    int i;

    if (chain != NULL)
        top = xmlDocGetRootElement(chain);
    if ((top != NULL) &&
        ((xmlNewNs(top, BAD_CAST "urn:p", BAD_CAST "p") == NULL) ||
         (xmlSetProp(top, BAD_CAST "xml:lang", BAD_CAST "en") == NULL)))
        top = NULL;
    if (wide != NULL)
        root = xmlDocGetRootElement(wide);
    for (i = 0; (root != NULL) && (i < 1000); i++) {
        snprintf(name, sizeof(name), "p%d", i);
        if (xmlNewNs(root, BAD_CAST "urn:p", BAD_CAST name) == NULL)
            root = NULL;
    }
    if ((top == NULL) || (root == NULL) || (ctx == NULL)) {
        check(0, "namespace step test set up");
        goto done;
    }

    check(xp3SetContextNode(ctx, (xmlNodePtr) chain) == 0,
          "chain set as the context");
    checkEval(NULL, ctx, "count(//* ! namespace-uri-for-prefix('p', .))",
              "integer:1001");
    xp3SetMaxSteps(ctx, 100000);
    checkEval(NULL, ctx, "namespace-uri-for-prefix('p', //b), "
              "in-scope-prefixes(//b), lang('en', //b)",
              "anyURI:urn:p string:p string:xml boolean:true");
    checkEval(NULL, ctx, "count(//* ! namespace-uri-for-prefix('p', .))",
              "error:XPDY0130");
    checkEval(NULL, ctx, "count(//* ! in-scope-prefixes(.))",
              "error:XPDY0130");
    checkEval(NULL, ctx, "count(//*[lang('en')])", "error:XPDY0130");

    xp3SetMaxSteps(ctx, 0);
    check(xp3SetContextNode(ctx, (xmlNodePtr) wide) == 0,
          "declarations set as the context");
    checkEval(NULL, ctx, "count(in-scope-prefixes(r))", "integer:1001");
    xp3SetMaxSteps(ctx, 100000);
    checkEval(NULL, ctx, "namespace-uri-for-prefix('p999', r)",
              "anyURI:urn:p");
    checkEval(NULL, ctx, "count(in-scope-prefixes(r))", "error:XPDY0130");

done:
    xp3FreeDynamicContext(ctx);
    xmlFreeDoc(wide);
    xmlFreeDoc(chain);
}

/*
 * fn:base-uri counts a step per node from the one whose base it gives
 * up to the root, as libxml2 may read the xml:base of each: on a
 * chain, each node costs its depth.
 */
static void
testBaseUriSteps(void) {
    xmlDocPtr chain = chainDoc(1000, "leaf");
    xp3DynamicContext *ctx = xp3NewDynamicContext();

    if (chain != NULL)
        chain->URL = xmlStrdup(BAD_CAST URI_DOC);
    if ((chain == NULL) || (chain->URL == NULL) || (ctx == NULL) ||
        (xp3SetContextNode(ctx, (xmlNodePtr) chain) < 0)) {
        check(0, "base URI step test set up");
    } else {
        checkEval(NULL, ctx, "count(//* ! base-uri())", "integer:1001");
        xp3SetMaxSteps(ctx, 100000);
        checkEval(NULL, ctx, "count(//*), base-uri(//b)",
                  "integer:1001 anyURI:" URI_DOC);
        checkEval(NULL, ctx, "count(//* ! base-uri())", "error:XPDY0130");
    }
    xp3FreeDynamicContext(ctx);
    xmlFreeDoc(chain);
}

/*
 * fn:sort counts a step per position of two keys it compares, so keys
 * that are long ranges, which their conversion reads for next to
 * nothing, are bounded by the step limit too, as in fn:deep-equal
 */
static void
testSortKeySteps(void) {
    xp3DynamicContext *ctx = xp3NewDynamicContext();

    if (ctx == NULL) {
        check(0, "sort step test set up");
        return;
    }
    checkEval(NULL, ctx, "count(sort(1 to 100, (), "
              "function($x) { 1 to 1000 }))", "integer:100");
    xp3SetMaxSteps(ctx, 100000);
    checkEval(NULL, ctx, "count(sort(1 to 10, (), "
              "function($x) { 1 to 1000 }))", "integer:10");
    checkEval(NULL, ctx, "count(sort(1 to 100, (), "
              "function($x) { 1 to 100000 }))", "error:XPDY0130");
    xp3FreeDynamicContext(ctx);
}

/*
 * Nested maps: a chain a million maps deep frees without recursion,
 * and recursion through one in fn:deep-equal and in type matching
 * ends at the depth limit
 */
static void
testMapChains(void) {
    checkEval(NULL, NULL, "fold-left(1 to 1000000, map {}, "
              "function($m, $i) { map { 1: $m } }) instance of map(*)",
              "boolean:true");
    checkEval(NULL, NULL, "let $a := fold-left(1 to 100, map {}, "
              "function($m, $i) { map { 1: $m } }), "
              "$b := fold-left(1 to 100, map {}, "
              "function($m, $i) { map { 1: $m } }) "
              "return deep-equal($a, $b)", "boolean:true");
    checkEval(NULL, NULL, "let $a := fold-left(1 to 3000, map {}, "
              "function($m, $i) { map { 1: $m } }), "
              "$b := fold-left(1 to 3000, map {}, "
              "function($m, $i) { map { 1: $m } }) "
              "return deep-equal($a, $b)", "error:XPDY0130");
}

/*
 * Nested arrays: a chain a million arrays deep frees without recursion,
 * and recursion through one in atomization, array:flatten,
 * fn:deep-equal and map:find ends at the depth limit
 */
static void
testArrayChains(void) {
    checkEval(NULL, NULL, "fold-left(1 to 1000000, [], "
              "function($a, $i) { [$a] }) instance of array(*)",
              "boolean:true");
    checkEval(NULL, NULL, "fold-left(1 to 1000000, map {}, "
              "function($m, $i) { [map { 1: $m }] }) ! array:size(.)",
              "integer:1");
    checkEval(NULL, NULL, "let $a := fold-left(1 to 100, [1], "
              "function($a, $i) { [$a] }) "
              "return (data($a), array:flatten($a), "
              "deep-equal($a, fold-left(1 to 100, [1], "
              "function($a, $i) { [$a] })), map:find($a, 1))",
              "integer:1 integer:1 boolean:true []");
    /* Each array leaves the level it entered: 3000 arrays side by side
     * stay below the limit */
    checkEval(NULL, NULL, "let $s := (1 to 3000) ! [.] "
              "return (count(data($s)), count(array:flatten($s)), "
              "deep-equal($s, (1 to 3000) ! [.]), "
              "array:size(map:find($s ! map { 1: . }, 1)), "
              "$s instance of array(xs:integer)+)",
              "integer:3000 integer:3000 boolean:true integer:3000 "
              "boolean:true");
    checkEval(NULL, NULL, "data(fold-left(1 to 3000, [1], "
              "function($a, $i) { [$a] }))", "error:XPDY0130");
    checkEval(NULL, NULL, "array:flatten(fold-left(1 to 3000, [1], "
              "function($a, $i) { [$a] }))", "error:XPDY0130");
    checkEval(NULL, NULL, "let $a := fold-left(1 to 3000, [1], "
              "function($a, $i) { [$a] }), "
              "$b := fold-left(1 to 3000, [1], "
              "function($a, $i) { [$a] }) "
              "return deep-equal($a, $b)", "error:XPDY0130");
    checkEval(NULL, NULL, "map:find(fold-left(1 to 3000, map {}, "
              "function($m, $i) { [$m] }), 1)", "error:XPDY0130");
}

/*
 * fn:error: the code with its namespace, and the description as the
 * message
 */
static void
testUserErrors(void) {
    static const struct {
        const char *expr;
        const char *ns;
        const char *message;
    } cases[] = {
        { "error()", XP3_ERR_NS, NULL },
        { "error((), 'boom')", XP3_ERR_NS, "boom" },
        { "error((), xs:anyURI('urn:x'), 1)", XP3_ERR_NS, "urn:x" },
        { "error((), ' ' || 1)", XP3_ERR_NS, " 1" }
    };
    size_t i;

    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        xp3Expr *expr = xp3Compile(NULL, BAD_CAST cases[i].expr, NULL);
        xp3Error *err = NULL;
        const xmlChar *message;

        check(xp3Evaluate(expr, NULL, &err) == NULL, cases[i].expr);
        message = xp3ErrorMessage(err);
        check((err != NULL) &&
              xmlStrEqual(xp3ErrorCode(err), BAD_CAST "FOER0000") &&
              xmlStrEqual(xp3ErrorNamespace(err), BAD_CAST cases[i].ns) &&
              (xp3ErrorLine(err) == 1) && (xp3ErrorColumn(err) == 1) &&
              (message != NULL) &&
              ((cases[i].message == NULL) ||
               xmlStrEqual(message, BAD_CAST cases[i].message)),
              cases[i].expr);
        xp3ErrorFree(err);
        xp3FreeExpr(expr);
    }
}

/* The context node is mapped to its XDM node when an evaluation
 * starts, so the tree may change after it is set. libxml2 merges a
 * text node into an adjacent one, but not a CDATA section, so these
 * build runs of more than one node. */
static void
testTreeChange(void) {
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xmlDocPtr doc = parseDoc("<r><a/>tx<b/></r>");
    xmlNodePtr root = xmlDocGetRootElement(doc);

    if ((ctx == NULL) || (root == NULL)) {
        check(0, "tree change test set up");
    } else {
        xmlNodePtr text = root->children->next;

        /* Text added before the context node starts its run */
        check(xp3SetContextNode(ctx, text) == 0, "text as the context node");
        checkEval(NULL, ctx, ".", "t:tx");
        check(xmlAddPrevSibling(text, xmlNewCDataBlock(doc, BAD_CAST "pre",
                                                       3)) != NULL,
              "CDATA section added before the context node");
        checkEval(NULL, ctx, ".", "t:pretx");
        checkEval(NULL, ctx, ". is ../text()[1]", "boolean:true");
        checkEval(NULL, ctx, "(. | ../text())[1] is .", "boolean:true");
        checkEval(NULL, ctx, "following-sibling::node()", "e:b");
        checkEval(NULL, ctx, "preceding-sibling::node()", "e:a");

        /* The node that started the run is removed */
        text = root->children->next;
        check(xp3SetContextNode(ctx, text->next) == 0,
              "a later node of the run as the context node");
        xmlUnlinkNode(text);
        xmlFreeNode(text);
        checkEval(NULL, ctx, ".", "t:tx");
        checkEval(NULL, ctx, ". is ../text()[1]", "boolean:true");

        /* The run loses its content, then gets it back */
        text = root->children->next;
        xmlNodeSetContent(text, BAD_CAST "");
        checkEval(NULL, ctx, ".", "error:XPDY0002");
        checkEval(NULL, ctx, "1", "error:XPDY0002");
        check(xp3SetContextNode(ctx, text) == -1,
              "no text without content as the context node");
        xmlNodeSetContent(text, BAD_CAST "back");
        checkEval(NULL, ctx, ".", "t:back");
    }
    xp3FreeDynamicContext(ctx);
    xmlFreeDoc(doc);
}

/* Text that libxml2 stored without checking it: a lead byte from 0xF8
 * is not UTF-8, so the text is no NCName or NMTOKEN, while the same
 * bytes with lead byte 0xF0 are U+10000, a name character. The string
 * functions count each byte that is not UTF-8 as one character, U+FFFD,
 * which the URI functions escape as such. */
static void
testInvalidUtf8(void) {
    static const struct {
        const char *text;
        const char *expected;
        const char *codepoints;
        const char *escaped;
    } cases[] = {
        { "\xf8\x90\x80\x80", "boolean:false",
          "integer:65533 integer:65533 integer:65533 integer:65533",
          "string:%EF%BF%BD%EF%BF%BD%EF%BF%BD%EF%BF%BD" },
        { "\xf0\x90\x80\x80", "boolean:true", "integer:65536",
          "string:%F0%90%80%80" }
    };
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    size_t i;

    check(ctx != NULL, "dynamic context created");
    for (i = 0; (ctx != NULL) && (i < sizeof(cases) / sizeof(cases[0]));
         i++) {
        xmlDocPtr doc = parseDoc("<r/>");
        xmlNodePtr root = xmlDocGetRootElement(doc);

        if ((root == NULL) || (xmlAddChild(root, xmlNewDocText(doc,
                BAD_CAST cases[i].text)) == NULL)) {
            check(0, "text node added");
            xmlFreeDoc(doc);
            break;
        }
        check(xp3SetContextNode(ctx, root) == 0, "context node set");
        checkEval(NULL, ctx, ". castable as xs:NCName", cases[i].expected);
        checkEval(NULL, ctx, ". castable as xs:NMTOKEN", cases[i].expected);
        checkEval(NULL, ctx, "string-to-codepoints(.)", cases[i].codepoints);
        checkEval(NULL, ctx, "encode-for-uri(.)", cases[i].escaped);
        xp3SetContextNode(ctx, NULL);
        xmlFreeDoc(doc);
    }
    xp3FreeDynamicContext(ctx);
}

/*
 * Matching and comparing text that libxml2 stored without checking
 * agree with counting it: a byte that isn't UTF-8 is U+FFFD, here
 * \xef\xbf\xbd, and results keep the bytes as they are. @a is the euro
 * sign, @b and @d bytes of it on their own, and @c holds one in the
 * middle; the @x of the two e elements differ only in that.
 */
static void
testInvalidUtf8Matching(void) {
    static const xp3EvalCase cases[] = {
        { "contains(@a, @b), contains(@a, @d), contains(@c, @b), "
          "contains(@c, '\xef\xbf\xbd'), contains('\xef\xbf\xbd', @d)",
          "boolean:false boolean:false boolean:true boolean:true "
          "boolean:true" },
        { "starts-with(@b, '\xef\xbf\xbd'), ends-with(@a, @d), "
          "starts-with(@c, 'a\xef\xbf\xbd'), "
          "ends-with(@c, '\xef\xbf\xbd" "b')",
          "boolean:true boolean:false boolean:true boolean:true" },
        { "substring-before(@a, @b), substring-after(@a, @b), "
          "substring-before(@c, '\xef\xbf\xbd'), substring-after(@c, @d), "
          "substring-before(@c, 'b'), substring-after(@c, 'a')",
          "string: string: string:a string:b string:a\x82 string:\x82" "b" },
        { "@b = '\xef\xbf\xbd', @b eq '\xef\xbf\xbd', @b = @d, "
          "@b gt '\xe2\x82\xac', @b lt '\xf0\x90\x80\x80', @a = @b",
          "boolean:true boolean:true boolean:true boolean:true "
          "boolean:true boolean:false" },
        { "compare(@b, '\xef\xbf\xbd'), compare(@b, '\xe2\x82\xac'), "
          "compare(@a, @b), codepoint-equal(@b, '\xef\xbf\xbd'), "
          "codepoint-equal(@c, 'a\xef\xbf\xbd" "b')",
          "integer:0 integer:1 integer:-1 boolean:true boolean:true" },
        { "distinct-values((@b, '\xef\xbf\xbd', @d)), "
          "index-of(('\xef\xbf\xbd', @a, @d), @b), "
          "contains-token(@b, ' \xef\xbf\xbd ')",
          "untypedAtomic:\x82 integer:1 integer:3 boolean:true" },
        { "deep-equal(data(@b), '\xef\xbf\xbd'), deep-equal(e[1], e[2]), "
          "max((string(@b), '\xe2\x82\xac')), "
          "min((string(@b), '\xe2\x82\xac')), "
          "distinct-values((@b, 'B'), " HTML_ASCII ")",
          "boolean:true boolean:true string:\x82 string:\xe2\x82\xac "
          "untypedAtomic:\x82 string:B" },
        /* Results copy the bytes as they are */
        { "translate(@c, 'a', 'A'), normalize-space(@c), substring(@c, 2, 1), "
          "string-length(@c)",
          "string:A\x82" "b string:a\x82" "b string:\x82 integer:3" },
        { "upper-case(@c), lower-case(@c), normalize-unicode(@c), "
          "normalize-unicode(@c, 'NFKD'), normalize-unicode(@b || '\xcc\x81')",
          "string:A\x82" "B string:a\x82" "b string:a\x82" "b "
          "string:a\x82" "b string:\x82\xcc\x81" },
        { "matches(@c, '^a.b$'), matches(@b, '^\xef\xbf\xbd$'), "
          "replace(@c, 'b', 'B'), tokenize(@c, '\xef\xbf\xbd')",
          "boolean:true boolean:true string:a\x82" "B string:a string:b" }
    };
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xmlDocPtr doc = parseDoc("<r><e/><e/></r>");
    xmlNodePtr root = xmlDocGetRootElement(doc);
    size_t i;

    if ((ctx == NULL) || (root == NULL) ||
        (xmlNewProp(root, BAD_CAST "a", BAD_CAST "\xe2\x82\xac") == NULL) ||
        (xmlNewProp(root, BAD_CAST "b", BAD_CAST "\x82") == NULL) ||
        (xmlNewProp(root, BAD_CAST "c", BAD_CAST "a\x82" "b") == NULL) ||
        (xmlNewProp(root, BAD_CAST "d", BAD_CAST "\xac") == NULL) ||
        (xmlNewProp(root->children, BAD_CAST "x",
                    BAD_CAST "\x82") == NULL) ||
        (xmlNewProp(root->last, BAD_CAST "x",
                    BAD_CAST "\xef\xbf\xbd") == NULL) ||
        (xp3SetContextNode(ctx, root) != 0)) {
        check(0, "invalid UTF-8 matching set up");
        goto done;
    }
    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
        checkEval(NULL, ctx, cases[i].expr, cases[i].expected);

done:
    xp3FreeDynamicContext(ctx);
    xmlFreeDoc(doc);
}

/*
 * Variables
 */

static void
testVariables(void) {
    xmlDocPtr doc = parseDoc(xp3TestDoc);
    xp3StaticContext *sctx = xp3NewStaticContext();
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    const xmlChar *hello = BAD_CAST "hello";
    xp3Sequence *nodes = NULL;
    xp3Sequence *text = xp3NewStringSequence(&hello, 1);
    xmlNodePtr list[2];

    if ((doc == NULL) || (sctx == NULL) || (ctx == NULL) ||
        (text == NULL)) {
        check(0, "variable test set up");
        goto done;
    }
    list[0] = xmlDocGetRootElement(doc)->last;              /* z */
    list[1] = xmlDocGetRootElement(doc)->children;          /* x1 */
    nodes = xp3NewNodeSequence(list, 2);
    check(nodes != NULL, "node sequence created");
    check((xp3DeclareVariable(sctx, NULL, BAD_CAST "v") == 0) &&
          (xp3DeclareVariable(sctx, BAD_CAST "urn:w", BAD_CAST "w") == 0) &&
          (xp3DeclareNamespace(sctx, BAD_CAST "w", BAD_CAST "urn:w") == 0),
          "variables declared");

    checkEval(sctx, ctx, "$v", "error:XPDY0002");
    checkEval(sctx, ctx, "1", "integer:1");
    check(xp3BindVariable(ctx, NULL, BAD_CAST "v", nodes) == 0,
          "variable bound");
    checkEval(sctx, ctx, "$v", "e:z e:x#x1");
    checkEval(sctx, ctx, "$v/.", "e:x#x1 e:z");
    checkEval(sctx, ctx, "$v[1]/x", "e:x#x3");
    checkEval(sctx, ctx, "$v/@id", "a:id");
    checkEval(sctx, ctx, "for $v in (1, 2) return $v",
              "integer:1 integer:2");
    checkEval(sctx, ctx, "$w:w", "error:XPDY0002");
    check(xp3BindVariable(ctx, BAD_CAST "urn:w", BAD_CAST "w", text) == 0,
          "variable in a namespace bound");
    checkEval(sctx, ctx, "$w:w", "string:hello");
    checkEval(sctx, ctx, "$Q{urn:w}w, $v", "string:hello e:z e:x#x1");
    check(xp3BindVariable(ctx, BAD_CAST "", BAD_CAST "v", text) == 0,
          "variable rebound, empty namespace");
    checkEval(sctx, ctx, "$v", "string:hello");
    check(xp3BindVariable(ctx, NULL, BAD_CAST "v", NULL) == 0,
          "variable unbound");
    checkEval(sctx, ctx, "$v", "error:XPDY0002");
    check(xp3BindVariable(ctx, NULL, BAD_CAST "never", NULL) == 0,
          "unbinding an unbound variable");
    check(xp3BindVariable(ctx, NULL, NULL, text) == -1, "no name");
    check(xp3BindVariable(NULL, NULL, BAD_CAST "v", text) == -1,
          "no context");

done:
    xp3FreeSequence(nodes);
    xp3FreeSequence(text);
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(sctx);
    xmlFreeDoc(doc);
}

/*
 * Limits, xp3EvaluateBoolean and errors
 */

static void
testLimits(void) {
    xmlDocPtr doc = parseDoc(xp3TestDoc);
    xp3DynamicContext *ctx = xp3NewDynamicContext();

    if ((doc == NULL) || (ctx == NULL)) {
        check(0, "limit test set up");
        goto done;
    }
    xp3SetContextNode(ctx, xmlDocGetRootElement(doc));
    check(xp3SetMaxSequenceLength(ctx, 0) == -1, "a limit of 0");
    check(xp3SetMaxSequenceLength(NULL, 5) == -1, "no context");
    check(xp3SetMaxSequenceLength(ctx, 2) == 0, "limit set");
    checkEval(NULL, ctx, "x", "e:x#x1 e:x#x2");
    checkEval(NULL, ctx, "(1, 2)", "integer:1 integer:2");
    checkEval(NULL, ctx, "(1, 2, 3)", "error:XPDY0130");
    checkEval(NULL, ctx, "*", "error:XPDY0130");
    checkEval(NULL, ctx, "//x", "error:XPDY0130");
    checkEval(NULL, ctx, "(1, 2, 3)", "error:XPDY0130");
    /* Folded to one item, so no sequence of three is built */
    checkEval(NULL, ctx, "(1, 2, 3)[2]", "integer:2");
    checkEval(NULL, ctx, "(x, x)[1]", "error:XPDY0130");
    checkEval(NULL, ctx, "for $i in (1, 2) return ($i, $i)", "error:XPDY0130");

done:
    xp3FreeDynamicContext(ctx);
    xmlFreeDoc(doc);
}

/* An evaluation with $n bound to an integer */
static void
checkLoop(const xp3StaticContext *sctx, xp3DynamicContext *ctx, int64_t n,
          const char *expected) {
    xp3Sequence *value = xp3NewIntegerSequence(&n, 1);

    check((value != NULL) &&
          (xp3BindVariable(ctx, NULL, BAD_CAST "n", value) == 0),
          "$n bound");
    xp3FreeSequence(value);
    checkEval(sctx, ctx, "count(for $i in 1 to $n, $j in 1 to $n return $i)",
              expected);
}

/*
 * The limit on steps at run time. With $n = 100 the loop below takes
 * 10,305 steps, so 15,000 fit one evaluation but not two.
 */
static void
testStepLimit(void) {
    xp3StaticContext *sctx = xp3NewStaticContext();
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3Expr *expr = NULL;
    xp3Error *err = NULL;
    int i;

    if ((sctx == NULL) || (ctx == NULL) ||
        (xp3DeclareVariable(sctx, NULL, BAD_CAST "n") < 0)) {
        check(0, "step limit test set up");
        goto done;
    }
    check(xp3SetMaxSteps(NULL, 5) == -1, "no context");

    /* No limit by default, and with 0 */
    checkLoop(sctx, ctx, 200, "integer:40000");
    check(xp3SetMaxSteps(ctx, 15000) == 0, "limit set");
    checkLoop(sctx, ctx, 200, "error:XPDY0130");
    checkLoop(sctx, ctx, 1000000, "error:XPDY0130");
    check(xp3SetMaxSteps(ctx, 0) == 0, "limit removed");
    checkLoop(sctx, ctx, 200, "integer:40000");

    /* The count starts again with each evaluation */
    xp3SetMaxSteps(ctx, 15000);
    checkLoop(sctx, ctx, 100, "integer:10000");
    expr = xp3Compile(sctx, BAD_CAST "count(for $i in 1 to $n, $j in 1 to "
                      "$n return $i) eq 10000", NULL);
    for (i = 0; i < 5; i++)
        check(xp3EvaluateBoolean(expr, ctx, NULL) == 1,
              "each evaluation has the whole limit");

    /* The message names the limit */
    checkLoop(sctx, ctx, 200, "error:XPDY0130");
    xp3FreeExpr(expr);
    expr = xp3Compile(sctx, BAD_CAST "count(for $i in 1 to $n, $j in 1 to "
                      "$n return $i)", NULL);
    check((expr != NULL) && (xp3Evaluate(expr, ctx, &err) == NULL) &&
          xmlStrEqual(xp3ErrorMessage(err), BAD_CAST
                      "the evaluation needs more than 15000 steps"),
          "the message of the step limit");
    xp3ErrorFree(err);

done:
    xp3FreeExpr(expr);
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(sctx);
}

/*
 * The limit on nesting. -(-(-(-$n))) takes five levels: the four signs
 * and $n, which is at column 8.
 */
static void
testDepthLimit(void) {
    static const char nested[] = "-(-(-(-$n)))";
    static const int64_t one = 1;
    xp3StaticContext *sctx = xp3NewStaticContext();
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3Sequence *value = xp3NewIntegerSequence(&one, 1);
    xp3Expr *expr = NULL;
    xp3Error *err = NULL;
    xp3Sequence *result;

    if ((sctx == NULL) || (ctx == NULL) || (value == NULL) ||
        (xp3DeclareVariable(sctx, NULL, BAD_CAST "n") < 0) ||
        (xp3BindVariable(ctx, NULL, BAD_CAST "n", value) < 0)) {
        check(0, "depth limit test set up");
        goto done;
    }
    check(xp3SetMaxDepth(NULL, 5) == -1, "no context");
    check(xp3SetMaxDepth(ctx, 0) == -1, "a limit of 0");

    /* The default is far above, and 0 left it unchanged */
    checkEval(sctx, ctx, nested, "integer:1");
    check(xp3SetMaxDepth(ctx, 4) == 0, "limit set");
    checkEval(sctx, ctx, nested, "error:XPDY0130");
    check(xp3SetMaxDepth(ctx, 5) == 0, "limit raised");
    checkEval(sctx, ctx, nested, "integer:1");

    /* A level ends with its expression, so siblings don't add up */
    xp3SetMaxDepth(ctx, 2);
    checkEval(sctx, ctx, "($n, $n, $n, $n)",
              "integer:1 integer:1 integer:1 integer:1");

    /* A part folded while compiling takes one level */
    xp3SetMaxDepth(ctx, 1);
    checkEval(sctx, ctx, "-(-(-(-1)))", "integer:1");

    /* The error is at the node one level too deep, and names the
     * limit */
    xp3SetMaxDepth(ctx, 4);
    expr = xp3Compile(sctx, BAD_CAST nested, NULL);
    result = NULL;
    if (expr != NULL)
        result = xp3Evaluate(expr, ctx, &err);
    check((expr != NULL) && (result == NULL) && (err != NULL) &&
          xmlStrEqual(xp3ErrorCode(err), BAD_CAST "XPDY0130") &&
          (xp3ErrorLine(err) == 1) && (xp3ErrorColumn(err) == 8) &&
          xmlStrEqual(xp3ErrorMessage(err), BAD_CAST
                      "the evaluation needs more than 4 levels of "
                      "nesting"),
          "the position and message of the depth limit");
    xp3FreeSequence(result);
    xp3ErrorFree(err);

done:
    xp3FreeExpr(expr);
    xp3FreeSequence(value);
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(sctx);
}

/*
 * A limit raises err:XPDY0130, in the W3C namespace, whether compiling
 * or evaluating finds it
 */
static void
testLimitErrorCode(void) {
    xp3StaticContext *sctx = xp3NewStaticContext();
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3Expr *expr = NULL;
    xp3Error *err = NULL;
    xp3Sequence *result = NULL;

    if ((sctx == NULL) || (ctx == NULL)) {
        check(0, "limit error test set up");
        goto done;
    }

    /* Compiling: parentheses nested deeper than the parse depth */
    sctx->maxParseDepth = 3;
    expr = xp3Compile(sctx, BAD_CAST "((((1))))", &err);
    check((expr == NULL) && (err != NULL) &&
          xmlStrEqual(xp3ErrorCode(err), BAD_CAST "XPDY0130") &&
          xmlStrEqual(xp3ErrorNamespace(err), BAD_CAST XP3_ERR_NS),
          "a limit found while compiling is err:XPDY0130");
    xp3FreeExpr(expr);
    xp3ErrorFree(err);
    err = NULL;
    sctx->maxParseDepth = XP3_DEFAULT_MAX_PARSE_DEPTH;

    /* Evaluating: a sequence longer than the limit */
    xp3SetMaxSequenceLength(ctx, 2);
    expr = xp3Compile(sctx, BAD_CAST "(1, 2, 3)", NULL);
    if (expr != NULL)
        result = xp3Evaluate(expr, ctx, &err);
    check((expr != NULL) && (result == NULL) && (err != NULL) &&
          xmlStrEqual(xp3ErrorCode(err), BAD_CAST "XPDY0130") &&
          xmlStrEqual(xp3ErrorNamespace(err), BAD_CAST XP3_ERR_NS),
          "a limit found while evaluating is err:XPDY0130");
    xp3FreeSequence(result);
    xp3ErrorFree(err);
    xp3FreeExpr(expr);

done:
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(sctx);
}

/*
 * The string functions and comparisons count a step per 256 bytes
 * they read or make, so a limit on operations bounds them: a string of
 * 4 MB takes 16,384 steps to read.
 */
static void
testStringSteps(void) {
    static const size_t size = 4 * 1024 * 1024;
    xp3StaticContext *sctx = xp3NewStaticContext();
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xmlChar *str = xmlMalloc(size + 1);
    xp3Sequence *seq = NULL;
    size_t i;

    if ((sctx == NULL) || (ctx == NULL) || (str == NULL)) {
        check(0, "string step test set up");
        goto done;
    }
    for (i = 0; i < size; i++)
        str[i] = (xmlChar) (((i % 4) < 2) ? 'a' : ' ');
    str[size] = 0;
    seq = xp3NewStringSequence((const xmlChar **) &str, 1);
    if ((seq == NULL) ||
        (xp3DeclareVariable(sctx, NULL, BAD_CAST "s") != 0) ||
        (xp3BindVariable(ctx, NULL, BAD_CAST "s", seq) != 0)) {
        check(0, "string step variable bound");
        goto done;
    }

    xp3SetMaxSteps(ctx, 100000);
    checkEval(sctx, ctx, "string-length($s)", "integer:4194304");
    xp3SetMaxSteps(ctx, 10000);
    checkEval(sctx, ctx, "string-length('abc')", "integer:3");
    checkEval(sctx, ctx, "string-length($s)", "error:XPDY0130");
    checkEval(sctx, ctx, "normalize-space($s)", "error:XPDY0130");
    checkEval(sctx, ctx, "contains($s, 'b')", "error:XPDY0130");
    checkEval(sctx, ctx, "translate($s, 'a', 'b')", "error:XPDY0130");
    checkEval(sctx, ctx, "upper-case($s)", "error:XPDY0130");
    checkEval(sctx, ctx, "lower-case($s)", "error:XPDY0130");
    checkEval(sctx, ctx, "normalize-unicode($s)", "error:XPDY0130");
    checkEval(sctx, ctx, "normalize-unicode($s, '')", "error:XPDY0130");
    checkEval(sctx, ctx, "normalize-unicode('a', $s)", "error:XPDY0130");
    checkEval(sctx, ctx, "compare($s, $s)", "error:XPDY0130");
    checkEval(sctx, ctx, "$s eq $s", "error:XPDY0130");
    checkEval(sctx, ctx, "$s = $s", "error:XPDY0130");
    checkEval(sctx, ctx, "count(distinct-values(($s, $s)))", "error:XPDY0130");
    checkEval(sctx, ctx, "concat($s, 'a') instance of xs:string",
              "error:XPDY0130");
    checkEval(sctx, ctx, "($s || 'a') instance of xs:string",
              "error:XPDY0130");

done:
    xp3FreeSequence(seq);
    xmlFree(str);
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(sctx);
}

/*
 * Regular expressions
 */

/* Bind a variable to a string of count copies of a character */
static int
bindRepeated(xp3DynamicContext *ctx, const char *name, char c, size_t count) {
    xmlChar *str = xmlMalloc(count + 1);
    xp3Sequence *seq = NULL;
    int ret = -1;

    if (str != NULL) {
        memset(str, c, count);
        str[count] = 0;
        seq = xp3NewStringSequence((const xmlChar **) &str, 1);
    }
    if (seq != NULL)
        ret = xp3BindVariable(ctx, NULL, BAD_CAST name, seq);
    xp3FreeSequence(seq);
    xmlFree(str);
    return(ret);
}

static int
bindInteger(xp3DynamicContext *ctx, const char *name, int64_t value) {
    xp3Sequence *seq = xp3NewIntegerSequence(&value, 1);
    int ret = -1;

    if (seq != NULL)
        ret = xp3BindVariable(ctx, NULL, BAD_CAST name, seq);
    xp3FreeSequence(seq);
    return(ret);
}

/* The steps an evaluation takes: the lowest limit that lets it end */
static uint64_t
stepsTaken(const xp3Expr *expr, xp3DynamicContext *ctx) {
    uint64_t low = 1;
    uint64_t high = 100000000;

    while (low < high) {
        uint64_t mid = low + (high - low) / 2;
        xp3Sequence *result;

        xp3SetMaxSteps(ctx, mid);
        result = xp3Evaluate(expr, ctx, NULL);
        if (result != NULL)
            high = mid;
        else
            low = mid + 1;
        xp3FreeSequence(result);
    }
    xp3SetMaxSteps(ctx, 0);
    return(low);
}

/* Whether an evaluation fails with an error code and message */
static int
failsWith(const xp3StaticContext *sctx, xp3DynamicContext *ctx,
          const char *text, const char *code, const char *message) {
    xp3Expr *expr = xp3Compile(sctx, BAD_CAST text, NULL);
    xp3Sequence *result = NULL;
    xp3Error *err = NULL;
    int ret = 0;

    if (expr != NULL)
        result = xp3Evaluate(expr, ctx, &err);
    if ((result == NULL) && (err != NULL))
        ret = xmlStrEqual(xp3ErrorCode(err), BAD_CAST code) &&
              xmlStrEqual(xp3ErrorMessage(err), BAD_CAST message);
    xp3FreeSequence(result);
    xp3ErrorFree(err);
    xp3FreeExpr(expr);
    return(ret);
}

/*
 * Messages of errors around arrays: a sequence built by atomizing an
 * array past the sequence limit is that limit, not the length of a
 * string, and a coerced map or array is named as one
 */
static void
testArrayMessages(void) {
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    const char *limit = "a sequence would have more than 100 items";

    if ((ctx == NULL) || (xp3SetMaxSequenceLength(ctx, 100) < 0)) {
        check(0, "array message test set up");
        xp3FreeDynamicContext(ctx);
        return;
    }
    check(failsWith(NULL, ctx, "sum([1 to 200])", "XPDY0130", limit),
          "atomizing an array in a call is the sequence limit");
    check(failsWith(NULL, ctx, "count(data([1 to 200]))", "XPDY0130",
                    limit), "fn:data of an array is the sequence limit");
    check(failsWith(NULL, ctx, "[1 to 200] = 0", "XPDY0130", limit),
          "atomizing an array to compare is the sequence limit");
    check(failsWith(NULL, ctx, "function($f as function(xs:integer) as "
                    "xs:string) { $f(2) }(['a', 2])", "XPTY0004",
                    "the result of an array is an xs:integer, where "
                    "xs:string is expected"),
          "a coerced array is named as an array");
    check(failsWith(NULL, ctx, "function($f as function(xs:integer) as "
                    "xs:string) { $f('x') }(['a', 2])", "XPTY0004",
                    "argument 1 of an array is an xs:string, where "
                    "xs:integer is expected"),
          "a coerced array is named for its argument too");
    check(failsWith(NULL, ctx, "function($f as function(xs:anyAtomicType) "
                    "as xs:string) { $f(2) }(map { 2: 3 })", "XPTY0004",
                    "the result of a map is an xs:integer, where "
                    "xs:string is expected"),
          "a coerced map is named as a map");
    xp3FreeDynamicContext(ctx);
}

/*
 * FOCH0002 says why a collation is rejected when there is a reason,
 * and names the URI it rejected: a relative one without a static base
 * URI as relative, and one resolved against the base as resolved
 */
static void
testCollationMessages(void) {
    xp3StaticContext *sctx = xp3NewStaticContext();

    check(failsWith(NULL, NULL, "compare('a', 'b', 'http://x')",
                    "FOCH0002", "the collation \"http://x\" is not "
                    "supported"), "an unknown collation");
    check(failsWith(NULL, NULL, "compare('a', 'b', 'rel')", "FOCH0002",
                    "the collation \"rel\" is a relative URI, and there "
                    "is no static base URI to resolve it against"),
          "a relative collation without a static base URI");
    check(failsWith(NULL, NULL, "compare('a', 'b', "
                    "'http://www.w3.org/2013/collation/UCA?fallback=no')",
                    "FOCH0002", "the collation \"http://www.w3.org/2013/"
                    "collation/UCA?fallback=no\" is not supported: it asks "
                    "for the UCA without fallback, which is not "
                    "implemented"), "a UCA collation without fallback");
    if ((sctx == NULL) ||
        (xp3SetBaseURI(sctx, BAD_CAST "http://www.w3.org/2013/collation/")
         < 0)) {
        check(0, "collation message test set up");
    } else {
        check(failsWith(sctx, NULL, "compare('a', 'b', 'UCA?fallback=no')",
                        "FOCH0002", "the collation \"http://www.w3.org/2013/"
                        "collation/UCA?fallback=no\" is not supported: it "
                        "asks for the UCA without fallback, which is not "
                        "implemented"),
              "a relative collation resolved to a rejected UCA URI");
        check(failsWith(sctx, NULL, "compare('a', 'b', 'other')",
                        "FOCH0002", "the collation \"http://www.w3.org/2013/"
                        "collation/other\" is not supported"),
              "a relative collation resolved to an unknown URI");
    }
    xp3FreeStaticContext(sctx);
}

/*
 * Matching counts against the steps of the evaluation, and a program
 * too large to build raises XPDY0130 only where it could match. $s holds
 * 200,000 bytes, which take 781 steps to read; $t is set per check.
 */
static void
testRegexSteps(void) {
    xp3StaticContext *sctx = xp3NewStaticContext();
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3Expr *expr = NULL;
    uint64_t empty;
    uint64_t full;

    if ((sctx == NULL) || (ctx == NULL) ||
        (xp3DeclareVariable(sctx, NULL, BAD_CAST "s") != 0) ||
        (xp3DeclareVariable(sctx, NULL, BAD_CAST "t") != 0) ||
        (bindRepeated(ctx, "s", 'a', 200000) != 0)) {
        check(0, "regex step test set up");
        goto done;
    }

    /* 100,001 instructions are past the limit of the program, but a
     * subject of fewer bytes can't match */
    checkEval(sctx, ctx, "matches(substring($s, 1, 100000), 'a{100001}')",
              "boolean:false");
    check(failsWith(sctx, ctx, "matches($s, 'a{100001}')", "XPDY0130",
                    "regular expression too large"),
          "a program too large to build raises XPDY0130");
    checkEval(sctx, ctx, "tokenize($s, 'b{100001}')", "error:XPDY0130");

    /* Reading $s fits the limit, matching it doesn't */
    xp3SetMaxSteps(ctx, 900);
    checkEval(sctx, ctx, "string-length($s)", "integer:200000");
    check(failsWith(sctx, ctx, "matches($s, 'b')", "XPDY0130",
                    "the evaluation needs more than 900 steps"),
          "matching raises the step limit of the evaluation");
    checkEval(sctx, ctx, "matches($s, '(a)b\\1')", "error:XPDY0130");
    /* Exponential on the backtracking matcher, which only the steps
     * stop */
    xp3SetMaxSteps(ctx, 100000);
    checkEval(sctx, ctx, "matches(substring($s, 1, 40), '^(a|a)*\\1b')",
              "error:XPDY0130");
    xp3SetMaxSteps(ctx, 0);

    /* A search of 50 bytes takes less than a step, but the operations
     * left over add up over the calls of the evaluation */
    expr = xp3Compile(sctx, BAD_CAST "count(for $i in 1 to 2000 "
                      "return matches($t, 'x'))", NULL);
    if ((expr == NULL) || (bindRepeated(ctx, "t", 'a', 0) != 0)) {
        check(0, "regex step loop set up");
        goto done;
    }
    empty = stepsTaken(expr, ctx);
    if (bindRepeated(ctx, "t", 'a', 50) != 0) {
        check(0, "regex step loop set up");
        goto done;
    }
    full = stepsTaken(expr, ctx);
    /* At least an operation per byte */
    check(full >= empty + 2000 * 50 / XP3_REGEX_OPERATIONS_PER_STEP,
          "short searches add up to steps");

done:
    xp3FreeExpr(expr);
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(sctx);
}

/* The allocations an evaluation makes: the first one it can do
 * without, failing each in turn by bisection */
static int
allocationsMade(const xp3Expr *expr, xp3DynamicContext *ctx) {
    int low = 0;
    int high = 1000000;

    while (low < high) {
        int mid = low + (high - low) / 2;
        xp3Sequence *result;
        int injected;

        xp3TestAllocFailAt(mid);
        result = xp3Evaluate(expr, ctx, NULL);
        injected = xp3TestAllocFailed();
        xp3TestAllocFailAt(-1);
        xp3FreeSequence(result);
        if (injected)
            low = mid + 1;
        else
            high = mid;
    }
    return(low);
}

/* The allocations of $n calls cycling through $k patterns */
static int
patternAllocations(const xp3Expr *expr, xp3DynamicContext *ctx, int64_t n,
                   int64_t k) {
    if ((bindInteger(ctx, "n", n) != 0) || (bindInteger(ctx, "k", k) != 0))
        return(-1);
    return(allocationsMade(expr, ctx));
}

/*
 * The compiled patterns of an evaluation are kept, by pattern and
 * flags. Allocations show it: eight patterns in a loop compile once
 * each, however long the loop, while nine replace each other and
 * compile on every call.
 */
static void
testRegexCache(void) {
    xp3StaticContext *sctx = xp3NewStaticContext();
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3Expr *expr = NULL;
    int one40;
    int one80;
    int eight40;
    int eight80;
    int nine40;
    int nine80;

    if ((sctx == NULL) || (ctx == NULL) ||
        (xp3DeclareVariable(sctx, NULL, BAD_CAST "n") != 0) ||
        (xp3DeclareVariable(sctx, NULL, BAD_CAST "k") != 0)) {
        check(0, "regex cache test set up");
        goto done;
    }

    /* Results are those of each pattern and flags, also for flags of
     * the same length */
    checkEval(sctx, NULL, "for $i in 1 to 4 return "
              "matches('A', 'a', ('s', 'i')[$i mod 2 + 1])",
              "boolean:true boolean:false boolean:true boolean:false");
    checkEval(sctx, NULL, "for $i in 1 to 4 return "
              "replace('a.b', '.', '-', ('q', 'x')[$i mod 2 + 1])",
              "string:--- string:a-b string:--- string:a-b");
    checkEval(sctx, NULL, "(1 to 3) ! replace(string(.), '(\\d)', '<$1>'), "
              "for $i in 1 to 20 return tokenize('a1b', string($i mod 10))",
              "string:<1> string:<2> string:<3> string:a string:b "
              "string:a1b string:a1b string:a1b string:a1b string:a1b "
              "string:a1b string:a1b string:a1b string:a1b "
              "string:a string:b "
              "string:a1b string:a1b string:a1b string:a1b string:a1b "
              "string:a1b string:a1b string:a1b string:a1b");

    if (!xp3TestAllocInstall()) {
        xp3TestSkip("this libxml2 ignores xmlMemSetup()");
        xp3TestAllocRestore();
        goto done;
    }
    expr = xp3Compile(sctx, BAD_CAST "for $i in 1 to $n return "
                      "matches('ab', ('a+b', 'a+c', 'a+d', 'a+e', 'a+f', "
                      "'a+g', 'a+h', 'a+i', 'a+j')[$i mod $k + 1])", NULL);
    if (expr == NULL) {
        check(0, "regex cache expression compiled");
        xp3TestAllocRestore();
        goto done;
    }
    one40 = patternAllocations(expr, ctx, 40, 1);
    one80 = patternAllocations(expr, ctx, 80, 1);
    eight40 = patternAllocations(expr, ctx, 40, 8);
    eight80 = patternAllocations(expr, ctx, 80, 8);
    nine40 = patternAllocations(expr, ctx, 40, 9);
    nine80 = patternAllocations(expr, ctx, 80, 9);
    xp3TestAllocRestore();
    check((one40 > 0) && (eight40 > one40),
          "each new pattern compiles");
    check(eight80 - one80 == eight40 - one40,
          "eight patterns compile once each");
    check(nine80 - one80 > nine40 - one40,
          "nine patterns replace each other");

done:
    xp3FreeExpr(expr);
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(sctx);
}

/*
 * Compiling counts as steps, an operation per instruction built, and a
 * pattern found in the cache costs nothing more. Each pattern below
 * builds 60,003 instructions, 234 steps: 100 calls cycling through
 * eight of them compile eight times and fit 10,000 steps, through nine
 * they compile on every call and don't.
 */
static void
testRegexCompileSteps(void) {
    xp3StaticContext *sctx = xp3NewStaticContext();
    xp3DynamicContext *ctx = xp3NewDynamicContext();

    if ((sctx == NULL) || (ctx == NULL) ||
        (xp3DeclareVariable(sctx, NULL, BAD_CAST "k") != 0)) {
        check(0, "regex compile step test set up");
        goto done;
    }
    xp3SetMaxSteps(ctx, 10000);
    if (bindInteger(ctx, "k", 8) != 0) {
        check(0, "$k bound");
        goto done;
    }
    checkEval(sctx, ctx, "count(for $i in 1 to 100 return "
              "matches('x', ('a{60000}', 'b{60000}', 'c{60000}', 'd{60000}', "
              "'e{60000}', 'f{60000}', 'g{60000}', 'h{60000}', "
              "'i{60000}')[$i mod $k + 1]))", "integer:100");
    if (bindInteger(ctx, "k", 9) != 0) {
        check(0, "$k bound");
        goto done;
    }
    checkEval(sctx, ctx, "count(for $i in 1 to 100 return "
              "matches('x', ('a{60000}', 'b{60000}', 'c{60000}', 'd{60000}', "
              "'e{60000}', 'f{60000}', 'g{60000}', 'h{60000}', "
              "'i{60000}')[$i mod $k + 1]))", "error:XPDY0130");

done:
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(sctx);
}

/*
 * Dates, times and durations, evaluated with an implicit timezone of
 * -05:00, as in the examples of F&O 3.1, 9.4
 */
static const xp3EvalCase xp3DateTimeCases[] = {
    /* Casts */
    { "xs:date(' 2026-01-01 ')", "date:2026-01-01" },
    { "xs:untypedAtomic('2026-01-01Z') cast as xs:date", "date:2026-01-01Z" },
    { "xs:dateTime('2026-11-19T11:25:47.5+01:00') cast as xs:gMonthDay",
      "gMonthDay:--11-19+01:00" },
    { "xs:date('2026-11-19') cast as xs:dateTime",
      "dateTime:2026-11-19T00:00:00" },
    { "xs:duration('P1Y2M3D') cast as xs:yearMonthDuration",
      "yearMonthDuration:P1Y2M" },
    { "string(xs:dayTimeDuration('PT36H'))", "string:P1DT12H" },
    { "xs:time('24:00:00') || ''", "string:00:00:00" },
    { "xs:dateTimeStamp('2026-01-01T00:00:00Z') instance of xs:dateTime",
      "boolean:true" },
    { "xs:date('2026-02-29')", "error:FORG0001" },
    { "xs:date('2147483648-01-01')", "error:FODT0001" },
    { "'2147483648-01-01' castable as xs:date", "boolean:false" },
    { "xs:duration('PT9223372036854775808S')", "error:FODT0002" },
    { "'PT9223372036854775808S' castable as xs:duration", "boolean:false" },
    { "xs:dateTimeStamp('2026-01-01T00:00:00')", "error:FORG0001" },
    { "xs:dateTime('2026-01-01T00:00:00') cast as xs:dateTimeStamp",
      "error:FORG0001" },
    { "xs:time('12:00:00') cast as xs:date", "error:XPTY0004" },
    { "xs:time('12:00:00') castable as xs:date", "boolean:false" },
    { "if (xs:date('2026-01-01')) then 1 else 2", "error:FORG0006" },
    /* Value comparisons */
    { "xs:date('2026-01-01') eq xs:date('2026-01-01Z')", "boolean:false" },
    { "xs:date('2026-01-01') eq xs:date('2026-01-01-05:00')",
      "boolean:true" },
    { "xs:dateTime('2002-04-02T12:00:00') eq "
      "xs:dateTime('2002-04-02T23:00:00+06:00')", "boolean:true" },
    { "xs:time('08:00:00+09:00') lt xs:time('17:00:00-06:00')",
      "boolean:true" },
    { "xs:gYear('2026') ne xs:gYear('2027')", "boolean:true" },
    { "xs:gYear('1976-05:00') eq xs:gYear('1976')", "boolean:true" },
    { "xs:gYear('2026') lt xs:gYear('2027')", "error:XPTY0004" },
    { "xs:duration('P1Y') lt xs:duration('P2Y')", "error:XPTY0004" },
    { "xs:yearMonthDuration('P1Y') eq xs:duration('P12M')", "boolean:true" },
    { "xs:yearMonthDuration('P0M') eq xs:dayTimeDuration('PT0S')",
      "boolean:true" },
    { "xs:dayTimeDuration('PT1H') ge xs:dayTimeDuration('PT60M')",
      "boolean:true" },
    { "xs:date('2026-01-01') eq xs:dateTime('2026-01-01T00:00:00')",
      "error:XPTY0004" },
    /* General comparisons cast untyped values to the other type */
    { "xs:untypedAtomic('P1Y') < xs:yearMonthDuration('P13M')",
      "boolean:true" },
    { "xs:untypedAtomic('2026-01-01') = xs:date('2026-01-01-05:00')",
      "boolean:true" },
    { "(xs:date('2026-01-01'), xs:date('2026-01-03')) > "
      "xs:date('2026-01-02Z')", "boolean:true" },
    { "xs:untypedAtomic('x') = xs:date('2026-01-01')", "error:FORG0001" },
    { "xs:untypedAtomic('2026-01-01T00:00:00') = "
      "xs:dateTimeStamp('2026-01-01T00:00:00Z')", "error:FORG0001" },
    /* Sequence functions */
    { "distinct-values((xs:date('2026-01-01'), "
      "xs:date('2026-01-01-05:00'), xs:dateTime('2026-01-01T00:00:00')))",
      "date:2026-01-01 dateTime:2026-01-01T00:00:00" },
    { "count(distinct-values((xs:yearMonthDuration('P1Y'), "
      "xs:duration('P12M'), xs:dayTimeDuration('PT0S'), "
      "xs:yearMonthDuration('P0M'))))", "integer:2" },
    { "index-of((xs:time('24:00:00'), xs:time('00:00:00Z'), "
      "xs:time('19:00:00')), xs:time('00:00:00'))", "integer:1" },
    { "index-of((xs:gDay('---01'), 1, 'a'), xs:gDay('---01-05:00'))",
      "integer:1" },
    { "deep-equal((xs:gDay('---12'), xs:dayTimeDuration('P1D')), "
      "(xs:gDay('---12-05:00'), xs:duration('PT24H')))", "boolean:true" },
    { "deep-equal(xs:date('2026-01-01'), xs:dateTime('2026-01-01T00:00:00'))",
      "boolean:false" },
    { "min((xs:date('2026-01-02'), xs:date('2026-01-01Z')))",
      "date:2026-01-01Z" },
    { "max((xs:dayTimeDuration('PT1H'), xs:dayTimeDuration('PT61M')))",
      "dayTimeDuration:PT1H1M" },
    { "max((xs:time('23:00:00'), xs:time('23:30:00+14:00')))",
      "time:23:00:00" },
    { "min(xs:yearMonthDuration('P1M'))", "yearMonthDuration:P1M" },
    { "max((xs:date('2026-01-02'), xs:dateTime('2026-01-01T00:00:00')))",
      "error:FORG0006" },
    { "min((xs:yearMonthDuration('P1Y'), xs:dayTimeDuration('P1D')))",
      "error:FORG0006" },
    { "min(xs:duration('P1D'))", "error:FORG0006" },
    { "max((xs:gYear('2026'), xs:gYear('2027')))", "error:FORG0006" },
    { "sum((xs:dayTimeDuration('P1D'), xs:dayTimeDuration('P1D')))",
      "dayTimeDuration:P2D" },
    { "avg((xs:yearMonthDuration('P1M'), xs:yearMonthDuration('P2M')))",
      "yearMonthDuration:P2M" },
    { "sum((xs:yearMonthDuration('P1M'), xs:dayTimeDuration('P1D')))",
      "error:FORG0006" },
    { "sum((xs:dayTimeDuration('P1D'), 1))", "error:FORG0006" },
    { "avg(xs:duration('P1D'))", "error:FORG0006" },
    /* Arithmetic */
    { "xs:date('2026-01-01') + xs:dayTimeDuration('P1D')",
      "date:2026-01-02" },
    { "xs:yearMonthDuration('P1M') * 2", "yearMonthDuration:P2M" },
    { "xs:time('12:00:00') - xs:time('11:00:00')", "dayTimeDuration:PT1H" },
    { "xs:date('2026-01-02') - xs:date('2026-01-01Z')",
      "dayTimeDuration:P1DT5H" },
    { "xs:dayTimeDuration('P1D') div xs:dayTimeDuration('PT7S')",
      "decimal:12342.85714285714285714286" },
    { "'P1D' + xs:dayTimeDuration('P1D')", "error:XPTY0004" },
    { "xs:date('2026-01-01') + xs:date('2026-01-01')", "error:XPTY0004" },
    { "xs:date('2026-01-01') - xs:dateTime('2026-01-01T00:00:00')",
      "error:XPTY0004" },
    { "xs:duration('P1D') + xs:duration('P1D')", "error:XPTY0004" },
    { "xs:yearMonthDuration('P1M') + xs:dayTimeDuration('P1D')",
      "error:XPTY0004" },
    { "xs:dayTimeDuration('P1D') idiv xs:dayTimeDuration('P1D')",
      "error:XPTY0004" },
    { "2 div xs:dayTimeDuration('P1D')", "error:XPTY0004" },
    { "xs:gYear('2026') + xs:yearMonthDuration('P1Y')", "error:XPTY0004" },
    { "-xs:dayTimeDuration('P1D')", "error:XPTY0004" }
};

static void
testDateTimes(void) {
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3StaticContext *plain = xp3NewStaticContext();
    size_t i;

    if ((ctx == NULL) || (plain == NULL) ||
        (xp3SetImplicitTimezone(ctx, -300) < 0)) {
        check(0, "contexts set up");
    } else {
        plain->noOptimize = 1;
        for (i = 0; i < sizeof(xp3DateTimeCases) /
                        sizeof(xp3DateTimeCases[0]); i++) {
            checkEval(NULL, ctx, xp3DateTimeCases[i].expr,
                      xp3DateTimeCases[i].expected);
            checkEval(plain, ctx, xp3DateTimeCases[i].expr,
                      xp3DateTimeCases[i].expected);
        }
    }
    xp3FreeStaticContext(plain);
    xp3FreeDynamicContext(ctx);
}

static int clockReads;

/* 2026-11-19T10:25:47Z, at +05:30 */
static void
countingClock(xp3ClockReading *reading) {
    clockReads++;
    reading->seconds = INT64_C(1795083947);
    reading->nanoseconds = 0;
    reading->offset = 330;
}

/* Evaluate an expression and count the clock readings */
static int
readingsOf(xp3DynamicContext *ctx, const char *expr, const char *expected) {
    clockReads = 0;
    checkEval(NULL, ctx, expr, expected);
    return(clockReads);
}

/* Comparisons that need the implicit timezone, three times */
#define XP3_NEEDS_TIMEZONE \
    "xs:time('10:00:00') lt xs:time('04:30:01Z'), " \
    "xs:date('2026-01-01') eq xs:date('2026-01-01+05:30'), " \
    "count(distinct-values((xs:date('2026-01-01'), " \
    "xs:date('2026-01-01Z'))))"

static void
testDateTimeContext(void) {
    xp3DynamicContext *ctx = xp3NewDynamicContext();

    if (ctx == NULL) {
        check(0, "context created");
        return;
    }
    check(xp3SetImplicitTimezone(NULL, 0) < 0, "no context, no timezone");
    check(xp3SetImplicitTimezone(ctx, 841) < 0, "+14:01 is out of range");
    check(xp3SetImplicitTimezone(ctx, -841) < 0, "-14:01 is out of range");
    check(xp3SetCurrentDateTime(NULL, BAD_CAST "2026-01-01T00:00:00Z") < 0,
          "no context, no current dateTime");
    check(xp3SetCurrentDateTime(ctx, BAD_CAST "2026-01-01T00:00:00") < 0,
          "a current dateTime needs a timezone");
    check(xp3SetCurrentDateTime(ctx, BAD_CAST "2026-01-01Z") < 0,
          "a date is no current dateTime");
    check(xp3SetCurrentDateTime(ctx, BAD_CAST " 2026-01-01T00:00:00Z") < 0,
          "the current dateTime is a lexical form without spaces");

    /* By default, the clock is read once per evaluation that needs it,
     * and its local offset is the implicit timezone */
    ctx->clockSource = countingClock;
    check(readingsOf(ctx, XP3_NEEDS_TIMEZONE,
                     "boolean:true boolean:true integer:2") == 1,
          "the clock is read once per evaluation");
    check(readingsOf(ctx, XP3_NEEDS_TIMEZONE,
                     "boolean:true boolean:true integer:2") == 1,
          "and again for the next evaluation");
    check(readingsOf(ctx, "xs:date('2026-01-01Z') eq xs:date('2026-01-01Z')",
                     "boolean:true") == 0,
          "values with timezones don't read the clock");

    /* An implicit timezone set */
    check(xp3SetImplicitTimezone(ctx, 840) == 0, "+14:00 is set");
    check(readingsOf(ctx, "xs:date('2026-01-01') eq "
                     "xs:date('2026-01-01+14:00')", "boolean:true") == 0,
          "the implicit timezone set, without reading the clock");
    check(xp3SetImplicitTimezone(ctx, -840) == 0, "-14:00 is set");
    checkEval(NULL, ctx, "xs:date('2026-01-01') eq "
              "xs:date('2026-01-01-14:00')", "boolean:true");

    /* A current dateTime set gives the implicit timezone */
    check(xp3SetImplicitTimezone(ctx, XP3_TIMEZONE_LOCAL) == 0,
          "back to the default implicit timezone");
    check(xp3SetCurrentDateTime(ctx, BAD_CAST
                                "2026-01-01T00:00:00.5-03:00") == 0,
          "a current dateTime is set");
    check(readingsOf(ctx, "xs:date('2026-01-01') eq "
                     "xs:date('2026-01-01-03:00')", "boolean:true") == 0,
          "the timezone of the current dateTime, without the clock");
    check(xp3SetImplicitTimezone(ctx, 0) == 0, "UTC is set");
    checkEval(NULL, ctx, "xs:date('2026-01-01') eq xs:date('2026-01-01Z')",
              "boolean:true");
    check(xp3SetCurrentDateTime(ctx, NULL) == 0,
          "back to the system clock");
    check(xp3SetImplicitTimezone(ctx, XP3_TIMEZONE_LOCAL) == 0,
          "and the local offset");
    check(readingsOf(ctx, XP3_NEEDS_TIMEZONE,
                     "boolean:true boolean:true integer:2") == 1,
          "the clock is read again");

    /* The system clock, whatever the local offset */
    ctx->clockSource = NULL;
    checkEval(NULL, ctx, "xs:date('2026-01-01') eq xs:date('2026-01-01')",
              "boolean:true");
    xp3FreeDynamicContext(ctx);
}

/*
 * Folding has no implicit timezone: a comparison or a subtraction that
 * needs one stays for the evaluation, while values with timezones,
 * casts and adding a duration to a date fold
 */
/* fn:sort compares dates and times without a timezone in the implicit
 * timezone of the evaluation; equal ones keep their order */
static const xp3EvalCase xp3SortTimezoneCases[] = {
    /* At +01:00, 01:00:00 is 00:00:00Z */
    { "sort((xs:dateTime('2000-01-01T01:00:00'), "
      "xs:dateTime('2000-01-01T00:00:00Z')))",
      "dateTime:2000-01-01T01:00:00 dateTime:2000-01-01T00:00:00Z" },
    { "sort((xs:dateTime('2000-01-01T00:00:00Z'), "
      "xs:dateTime('2000-01-01T01:00:00')))",
      "dateTime:2000-01-01T00:00:00Z dateTime:2000-01-01T01:00:00" },
    { "sort((xs:dateTime('2000-01-01T00:30:00Z'), "
      "xs:dateTime('2000-01-01T00:00:00')))",
      "dateTime:2000-01-01T00:00:00 dateTime:2000-01-01T00:30:00Z" },
    { "sort((xs:date('2000-01-02'), xs:date('2000-01-01Z'), "
      "xs:date('2000-01-01+05:00')))",
      "date:2000-01-01+05:00 date:2000-01-01Z date:2000-01-02" },
    { "sort((xs:time('23:00:00'), xs:time('00:30:00+01:00')))",
      "time:00:30:00+01:00 time:23:00:00" }
};

static void
testSortTimezones(void) {
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3StaticContext *plain = xp3NewStaticContext();
    size_t i;

    if ((ctx == NULL) || (plain == NULL) ||
        (xp3SetImplicitTimezone(ctx, 60) < 0)) {
        check(0, "sort timezone test set up");
        goto done;
    }
    plain->noOptimize = 1;
    for (i = 0; i < sizeof(xp3SortTimezoneCases) /
                    sizeof(xp3SortTimezoneCases[0]); i++) {
        checkEval(NULL, ctx, xp3SortTimezoneCases[i].expr,
                  xp3SortTimezoneCases[i].expected);
        checkEval(plain, ctx, xp3SortTimezoneCases[i].expr,
                  xp3SortTimezoneCases[i].expected);
    }
    /* At -05:00, 00:30:00 is 05:30:00Z */
    xp3SetImplicitTimezone(ctx, -300);
    checkEval(NULL, ctx, "sort((xs:dateTime('2000-01-01T00:30:00'), "
              "xs:dateTime('2000-01-01T00:00:00Z')))",
              "dateTime:2000-01-01T00:00:00Z dateTime:2000-01-01T00:30:00");

done:
    xp3FreeStaticContext(plain);
    xp3FreeDynamicContext(ctx);
}

static void
testDateTimeFolding(void) {
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3Expr *open = xp3Compile(NULL, BAD_CAST "xs:date('2026-01-01') eq "
                               "xs:date('2026-01-01Z')", NULL);
    xp3Expr *closed = xp3Compile(NULL, BAD_CAST "xs:date('2026-01-01Z') eq "
                                 "xs:date('2026-01-01Z')", NULL);
    xp3Expr *cast = xp3Compile(NULL, BAD_CAST "xs:date('2026-01-01')",
                               NULL);
    xp3Expr *openDifference = xp3Compile(NULL, BAD_CAST
                                         "xs:date('2026-01-02') - "
                                         "xs:date('2026-01-01Z')", NULL);
    xp3Expr *closedDifference = xp3Compile(NULL, BAD_CAST
                                           "xs:date('2026-01-02Z') - "
                                           "xs:date('2026-01-01Z')", NULL);
    xp3Expr *moved = xp3Compile(NULL, BAD_CAST "xs:date('2026-01-31') + "
                                "xs:yearMonthDuration('P1M')", NULL);
    int utc;
    int ahead;

    if ((ctx == NULL) || (open == NULL) || (closed == NULL) ||
        (cast == NULL) || (openDifference == NULL) ||
        (closedDifference == NULL) || (moved == NULL)) {
        check(0, "expressions compiled");
        goto done;
    }
    check(open->ast->root->kind != XP3_AST_CONSTANT,
          "a comparison that needs the implicit timezone is not folded");
    check((open->ast->root->first->kind == XP3_AST_CONSTANT) &&
          (open->ast->root->last->kind == XP3_AST_CONSTANT),
          "its casts are");
    check(closed->ast->root->kind == XP3_AST_CONSTANT,
          "a comparison of values with timezones is folded");
    check(cast->ast->root->kind == XP3_AST_CONSTANT, "a cast is folded");
    check(openDifference->ast->root->kind != XP3_AST_CONSTANT,
          "a subtraction that needs the implicit timezone is not folded");
    check(closedDifference->ast->root->kind == XP3_AST_CONSTANT,
          "a subtraction of values with timezones is folded");
    check(moved->ast->root->kind == XP3_AST_CONSTANT,
          "adding a duration to a date without a timezone is folded");

    xp3SetImplicitTimezone(ctx, 0);
    utc = xp3EvaluateBoolean(open, ctx, NULL);
    checkEval(NULL, ctx, "xs:date('2026-01-02') - xs:date('2026-01-01Z')",
              "dayTimeDuration:P1D");
    xp3SetImplicitTimezone(ctx, 60);
    ahead = xp3EvaluateBoolean(open, ctx, NULL);
    checkEval(NULL, ctx, "xs:date('2026-01-02') - xs:date('2026-01-01Z')",
              "dayTimeDuration:PT23H");
    check((utc == 1) && (ahead == 0),
          "the result depends on the implicit timezone of the evaluation");
    check(xp3EvaluateBoolean(closed, ctx, NULL) == 1,
          "the folded comparison");
    checkEval(NULL, ctx, "xs:date('2026-01-02Z') - xs:date('2026-01-01Z')",
              "dayTimeDuration:P1D");
    checkEval(NULL, ctx, "xs:date('2026-01-31') + "
              "xs:yearMonthDuration('P1M')", "date:2026-02-28");

done:
    xp3FreeExpr(open);
    xp3FreeExpr(closed);
    xp3FreeExpr(cast);
    xp3FreeExpr(openDifference);
    xp3FreeExpr(closedDifference);
    xp3FreeExpr(moved);
    xp3FreeDynamicContext(ctx);
}

/*
 * Constant folding runs the regular expression functions, and an
 * error in the pattern stays an error of the evaluation
 */
static void
testRegexFolding(void) {
    xp3Error *err = NULL;
    xp3Expr *expr = xp3Compile(NULL, BAD_CAST "matches('a', '(')", &err);
    xp3Sequence *result = NULL;

    check(expr != NULL, "an invalid pattern compiles");
    if (expr != NULL)
        result = xp3Evaluate(expr, NULL, &err);
    check((result == NULL) && (err != NULL) &&
          xmlStrEqual(xp3ErrorCode(err), BAD_CAST "FORX0002"),
          "an invalid pattern raises FORX0002 when evaluated");
    xp3FreeSequence(result);
    xp3ErrorFree(err);
    xp3FreeExpr(expr);
    checkEval(NULL, NULL, "if (true()) then 1 else matches('a', '(')",
              "integer:1");
}

static int
evalBoolean(xp3DynamicContext *ctx, const char *expr, const char **code) {
    xp3Error *err = NULL;
    xp3Expr *compiled = xp3Compile(NULL, BAD_CAST expr, NULL);
    int ret = xp3EvaluateBoolean(compiled, ctx, &err);

    *code = (err != NULL) ? (const char *) xp3ErrorCode(err) : "";
    if (err != NULL) {
        static char saved[32];

        snprintf(saved, sizeof(saved), "%s", *code);
        *code = saved;
    }
    xp3ErrorFree(err);
    xp3FreeExpr(compiled);
    return(ret);
}

static void
testBoolean(void) {
    xmlDocPtr doc = parseDoc(xp3TestDoc);
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    const char *code;

    if ((doc == NULL) || (ctx == NULL)) {
        check(0, "boolean test set up");
        goto done;
    }
    xp3SetContextNode(ctx, xmlDocGetRootElement(doc));
    check(evalBoolean(ctx, "x", &code) == 1, "nodes are true");
    check(evalBoolean(ctx, "q", &code) == 0, "nothing is false");
    check(evalBoolean(ctx, "'a'", &code) == 1, "a string");
    check(evalBoolean(ctx, "0", &code) == 0, "zero");
    check((evalBoolean(ctx, "(1, 2)", &code) == -1) &&
          (strcmp(code, "FORG0006") == 0), "no effective boolean value");
    check((evalBoolean(ctx, "1 div 0", &code) == -1) &&
          (strcmp(code, "FOAR0001") == 0), "an evaluation error");
    check(xp3EvaluateBoolean(NULL, ctx, NULL) == -1, "no expression");
    check(xp3Evaluate(NULL, ctx, NULL) == NULL, "no expression");

done:
    xp3FreeDynamicContext(ctx);
    xmlFreeDoc(doc);
}

static void
testErrorPositions(void) {
    xp3Expr *expr = xp3Compile(NULL, BAD_CAST "(1, 2)/\n  child::x", NULL);
    xp3Error *err = NULL;

    check(xp3Evaluate(expr, NULL, &err) == NULL, "evaluation fails");
    check((err != NULL) &&
          xmlStrEqual(xp3ErrorCode(err), BAD_CAST "XPTY0019") &&
          (xp3ErrorLine(err) == 2) && (xp3ErrorColumn(err) == 3) &&
          (xp3ErrorNamespace(err) != NULL),
          "XPTY0019 at the step, line 2 column 3");
    xp3ErrorFree(err);
    err = NULL;
    check(xp3Evaluate(expr, NULL, NULL) == NULL, "no error wanted");
    xp3FreeExpr(expr);

    expr = xp3Compile(NULL, BAD_CAST "analyze-string('a', 'b')", NULL);
    err = NULL;
    check((xp3Evaluate(expr, NULL, &err) == NULL) && (err != NULL) &&
          xmlStrEqual(xp3ErrorCode(err), BAD_CAST "UNSUPPORTED") &&
          (xp3ErrorNamespace(err) == NULL) &&
          (strstr((const char *) xp3ErrorMessage(err),
                  " analyze-string#2 ") != NULL),
          "UNSUPPORTED names a function without its namespace");
    xp3ErrorFree(err);
    xp3FreeExpr(expr);

    /* A conversion error is at the argument, a call's own at its name */
    expr = xp3Compile(NULL, BAD_CAST "subsequence(1,\n  'a')", NULL);
    err = NULL;
    check((xp3Evaluate(expr, NULL, &err) == NULL) && (err != NULL) &&
          xmlStrEqual(xp3ErrorCode(err), BAD_CAST "XPTY0004") &&
          (xp3ErrorLine(err) == 2) && (xp3ErrorColumn(err) == 3),
          "XPTY0004 at the argument, line 2 column 3");
    xp3ErrorFree(err);
    xp3FreeExpr(expr);
    expr = xp3Compile(NULL, BAD_CAST "1,\n  exactly-one(())", NULL);
    err = NULL;
    check((xp3Evaluate(expr, NULL, &err) == NULL) && (err != NULL) &&
          xmlStrEqual(xp3ErrorCode(err), BAD_CAST "FORG0005") &&
          (xp3ErrorLine(err) == 2) && (xp3ErrorColumn(err) == 3),
          "FORG0005 at the call, line 2 column 3");
    xp3ErrorFree(err);
    xp3FreeExpr(expr);
}

/*
 * Sequences
 */

static void
testSequences(void) {
    xmlDocPtr doc = parseDoc(xp3TestDoc);
    xp3Expr *expr = xp3Compile(NULL, BAD_CAST "(1, 2.5, 1e2, 'a', /r/@a)",
                               NULL);
    xp3Sequence *seq = NULL;
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    const xmlChar *strs[2];
    xmlNodePtr list[1];
    xmlChar *str;

    if ((doc == NULL) || (expr == NULL) || (ctx == NULL)) {
        check(0, "sequence test set up");
        goto done;
    }
    xp3SetContextNode(ctx, (xmlNodePtr) doc);
    seq = xp3Evaluate(expr, ctx, NULL);
    check(xp3SequenceLength(seq) == 5, "five items");
    check(xp3SequenceItemKind(seq, 0) == XP3_ITEM_ATOMIC, "atomic kind");
    check(xp3SequenceItemKind(seq, 4) == XP3_ITEM_NODE, "node kind");
    check(xp3SequenceItemKind(seq, 5) == -1, "past the end");
    check(xp3SequenceNode(seq, 0) == NULL, "not a node");
    check(xp3SequenceNode(seq, 4) ==
          (xmlNodePtr) xmlDocGetRootElement(doc)->properties, "the node");
    check(xp3SequenceNode(seq, 9) == NULL, "no node past the end");
    str = xp3SequenceStringValue(seq, 1);
    check(xmlStrEqual(str, BAD_CAST "2.5"), "decimal string");
    xmlFree(str);
    str = xp3SequenceStringValue(seq, 2);
    check(xmlStrEqual(str, BAD_CAST "100"), "double string");
    xmlFree(str);
    str = xp3SequenceStringValue(seq, 4);
    check(xmlStrEqual(str, BAD_CAST "1"), "attribute string");
    xmlFree(str);
    check(xp3SequenceStringValue(seq, 5) == NULL, "no string past the end");
    check(xp3SequenceLength(NULL) == 0, "length of NULL");
    check(xp3SequenceItemKind(NULL, 0) == -1, "kind in NULL");

    list[0] = xmlNewReference(doc, BAD_CAST "&e;");
    check(xp3NewNodeSequence(list, 1) == NULL,
          "a node XDM doesn't have is rejected");
    xmlFreeNode(list[0]);
    check(xp3NewNodeSequence(NULL, 1) == NULL, "no nodes");
    xp3FreeSequence(xp3NewNodeSequence(NULL, 0));
    strs[0] = BAD_CAST "a";
    strs[1] = BAD_CAST "\xC3";
    check(xp3NewStringSequence(strs, 2) == NULL,
          "invalid UTF-8 is rejected");
    strs[1] = NULL;
    check(xp3NewStringSequence(strs, 2) == NULL, "no string");
    check(xp3NewStringSequence(NULL, 1) == NULL, "no strings");
    xp3FreeSequence(NULL);

done:
    xp3FreeSequence(seq);
    xp3FreeDynamicContext(ctx);
    xp3FreeExpr(expr);
    xmlFreeDoc(doc);
}

/*
 * Reading and building items, as language bindings do
 */

static xp3Sequence *
evaluate(xp3DynamicContext *ctx, const char *text) {
    xp3Expr *expr = xp3Compile(NULL, BAD_CAST text, NULL);
    xp3Sequence *seq = xp3Evaluate(expr, ctx, NULL);

    xp3FreeExpr(expr);
    return(seq);
}

/* Read an integer; value must stay unchanged unless ret is 0 */
static void
checkInteger(const xp3Sequence *seq, size_t index, int ret,
             int64_t expected, const char *what) {
    int64_t value = 7;
    int actual = xp3SequenceInteger(seq, index, &value);

    check((actual == ret) && (value == ((ret == 0) ? expected : 7)), what);
}

/* Read a double; value must stay unchanged unless ret is 0 */
static void
checkDouble(const xp3Sequence *seq, size_t index, int ret,
            double expected, const char *what) {
    double value = 7;
    int actual = xp3SequenceDouble(seq, index, &value);

    if (ret != 0)
        expected = 7;
    check((actual == ret) &&
          (isnan(expected) ? isnan(value) :
           ((value == expected) && (!signbit(value) == !signbit(expected)))),
          what);
}

/* Every reader gives -1 */
static void
checkNoValue(const xp3Sequence *seq, size_t index, const char *what) {
    check(xp3SequenceAtomicType(seq, index) == -1, what);
    checkInteger(seq, index, -1, 0, what);
    checkDouble(seq, index, -1, 0, what);
    check(xp3SequenceBoolean(seq, index) == -1, what);
}

static void
checkStringValue(const xp3Sequence *seq, size_t index, const char *expected,
                 const char *what) {
    xmlChar *str = xp3SequenceStringValue(seq, index);

    check(xmlStrEqual(str, BAD_CAST expected), what);
    xmlFree(str);
}

static void
testReadingItems(void) {
    xmlDocPtr doc = parseDoc(xp3TestDoc);
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3Sequence *seq = NULL;
    xp3Sequence *range = NULL;
    xp3Sequence *bigRange = NULL;
    int64_t integer;
    double number;

    if ((doc == NULL) || (ctx == NULL)) {
        check(0, "reading test set up");
        goto done;
    }
    xp3SetContextNode(ctx, xmlDocGetRootElement(doc));
    seq = evaluate(ctx, "(42, xs:int(5), (1 to 5)[3], "
                   "9223372036854775807, -9223372036854775808, "
                   "9223372036854775808, -9223372036854775809, "
                   "1000, 1000000000000000000, 1.5, 0.1, xs:float(0.1), "
                   "1e0 div 0, xs:double('NaN'), 1 eq 1, 1 eq 2, 'abc', "
                   "x[1])");
    check(xp3SequenceLength(seq) == 18, "items to read");

    check(xp3SequenceAtomicType(seq, 0) == XP3_TYPE_INTEGER, "42 type");
    checkInteger(seq, 0, 0, 42, "42 as an integer");
    checkDouble(seq, 0, 0, 42, "42 as a double");
    check(xp3SequenceBoolean(seq, 0) == -1, "42 is not a boolean");
    check(xp3SequenceAtomicType(seq, 1) == XP3_TYPE_INT, "xs:int type");
    checkInteger(seq, 1, 0, 5, "xs:int as an integer");
    checkDouble(seq, 1, 0, 5, "xs:int as a double");
    check(xp3SequenceAtomicType(seq, 2) == XP3_TYPE_INTEGER,
          "item of a range type");
    checkInteger(seq, 2, 0, 3, "item of a range as an integer");

    checkInteger(seq, 3, 0, INT64_MAX, "largest int64_t");
    checkInteger(seq, 4, 0, INT64_MIN, "smallest int64_t");
    checkInteger(seq, 5, 1, 0, "above int64_t");
    checkStringValue(seq, 5, "9223372036854775808", "above int64_t exactly");
    checkInteger(seq, 6, 1, 0, "below int64_t");
    checkStringValue(seq, 6, "-9223372036854775809",
                     "below int64_t exactly");
    checkDouble(seq, 5, 0, 9223372036854775808.0, "above int64_t as double");
    checkInteger(seq, 7, 0, 1000, "1000, trailing zeros");
    checkInteger(seq, 8, 0, INT64_C(1000000000000000000), "10^18");

    check(xp3SequenceAtomicType(seq, 9) == XP3_TYPE_DECIMAL, "decimal type");
    checkInteger(seq, 9, -1, 0, "a decimal is not an integer");
    checkDouble(seq, 9, 0, 1.5, "1.5 as a double");
    checkDouble(seq, 10, 0, 0.1, "0.1 as a double");
    check(xp3SequenceAtomicType(seq, 11) == XP3_TYPE_FLOAT, "float type");
    checkDouble(seq, 11, 0, (double) 0.1f, "xs:float(0.1) as a double");
    checkInteger(seq, 11, -1, 0, "a float is not an integer");
    checkDouble(seq, 12, 0, INFINITY, "infinity");
    checkDouble(seq, 13, 0, NAN, "NaN");

    check(xp3SequenceAtomicType(seq, 14) == XP3_TYPE_BOOLEAN,
          "boolean type");
    check(xp3SequenceBoolean(seq, 14) == 1, "true");
    check(xp3SequenceBoolean(seq, 15) == 0, "false");
    checkInteger(seq, 14, -1, 0, "a boolean is not an integer");
    checkDouble(seq, 14, -1, 0, "a boolean is not a number");

    check(xp3SequenceAtomicType(seq, 16) == XP3_TYPE_STRING, "string type");
    checkInteger(seq, 16, -1, 0, "a string is not an integer");
    checkDouble(seq, 16, -1, 0, "a string is not a number");
    check(xp3SequenceBoolean(seq, 16) == -1, "a string is not a boolean");

    check(xp3SequenceItemKind(seq, 17) == XP3_ITEM_NODE, "a node");
    checkNoValue(seq, 17, "a node is not atomic");
    checkNoValue(seq, 18, "no item past the end");
    checkNoValue(NULL, 0, "no item in NULL");
    check(xp3SequenceInteger(seq, 0, NULL) == -1, "integer to NULL");
    check(xp3SequenceDouble(seq, 0, NULL) == -1, "double to NULL");

    range = evaluate(ctx, "1 to 5");
    check((range != NULL) && (range->shape == XP3_SEQ_RANGE),
          "a range stays a range");
    check(xp3SequenceAtomicType(range, 2) == XP3_TYPE_INTEGER, "range type");
    checkInteger(range, 2, 0, 3, "range item as an integer");
    checkDouble(range, 4, 0, 5, "range item as a double");
    check(xp3SequenceBoolean(range, 0) == -1, "range item is no boolean");
    checkNoValue(range, 5, "no item past the end of a range");
    bigRange = evaluate(ctx, "9223372036854775806 to 9223372036854775807");
    check((bigRange != NULL) && (bigRange->shape == XP3_SEQ_RANGE),
          "a range up to the largest int64_t");
    checkInteger(bigRange, 1, 0, INT64_MAX, "last item of a range");

    integer = 7;
    number = 7;
    check((xp3SequenceInteger(NULL, 0, &integer) == -1) && (integer == 7) &&
          (xp3SequenceDouble(NULL, 0, &number) == -1) && (number == 7),
          "values unchanged without an item");

done:
    xp3FreeSequence(bigRange);
    xp3FreeSequence(range);
    xp3FreeSequence(seq);
    xp3FreeDynamicContext(ctx);
    xmlFreeDoc(doc);
}

static void
testBuildingSequences(void) {
    const int64_t integers[2] = { 1, INT64_MAX };
    const double doubles[3] = { 1.5, NAN, -0.0 };
    const int booleans[2] = { 0, 5 };
    const xmlChar *strs[2];
    const char *names[] = { "i", "d", "b", "s", "x" };
    xp3StaticContext *sctx = xp3NewStaticContext();
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3Sequence *empty[4];
    xp3Sequence *seq;
    int *many;
    size_t i;
    int ok;

    strs[0] = BAD_CAST "a";
    strs[1] = BAD_CAST "b";
    if ((sctx == NULL) || (ctx == NULL)) {
        check(0, "building test set up");
        goto done;
    }
    for (i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        check(xp3DeclareVariable(sctx, NULL, BAD_CAST names[i]) == 0,
              "variable declared");

    seq = xp3NewIntegerSequence(integers, 2);
    check((xp3SequenceLength(seq) == 2) &&
          (xp3SequenceAtomicType(seq, 1) == XP3_TYPE_INTEGER),
          "integer sequence");
    checkInteger(seq, 1, 0, INT64_MAX, "integer read back");
    check(xp3BindVariable(ctx, NULL, BAD_CAST "i", seq) == 0, "$i bound");
    xp3FreeSequence(seq);
    checkEval(sctx, ctx, "$i", "integer:1 integer:9223372036854775807");
    checkEval(sctx, ctx, "$i[2] - 1", "integer:9223372036854775806");
    checkEval(sctx, ctx, "$i[2] + 1", "integer:9223372036854775808");
    checkEval(sctx, ctx, "$i instance of xs:integer+", "boolean:true");

    seq = xp3NewDoubleSequence(doubles, 3);
    check((xp3SequenceLength(seq) == 3) &&
          (xp3SequenceAtomicType(seq, 0) == XP3_TYPE_DOUBLE),
          "double sequence");
    checkDouble(seq, 1, 0, NAN, "NaN read back");
    checkDouble(seq, 2, 0, -0.0, "negative zero read back");
    check(xp3BindVariable(ctx, NULL, BAD_CAST "d", seq) == 0, "$d bound");
    xp3FreeSequence(seq);
    checkEval(sctx, ctx, "$d", "double:1.5 double:NaN double:-0");
    checkEval(sctx, ctx, "$d[2] ne $d[2]", "boolean:true");
    checkEval(sctx, ctx, "$d instance of xs:double+", "boolean:true");

    seq = xp3NewBooleanSequence(booleans, 2);
    check((xp3SequenceBoolean(seq, 0) == 0) &&
          (xp3SequenceBoolean(seq, 1) == 1), "boolean sequence");
    check(xp3BindVariable(ctx, NULL, BAD_CAST "b", seq) == 0, "$b bound");
    xp3FreeSequence(seq);
    checkEval(sctx, ctx, "$b", "boolean:false boolean:true");
    checkEval(sctx, ctx, "$b[2]", "boolean:true");

    seq = xp3NewStringSequence(strs, 2);
    check((xp3SequenceLength(seq) == 2) &&
          (xp3SequenceAtomicType(seq, 1) == XP3_TYPE_STRING),
          "string sequence");
    check(xp3BindVariable(ctx, NULL, BAD_CAST "s", seq) == 0, "$s bound");
    xp3FreeSequence(seq);
    checkEval(sctx, ctx, "$s", "string:a string:b");
    checkEval(sctx, ctx, "$s[2]", "string:b");

    empty[0] = xp3NewIntegerSequence(NULL, 0);
    empty[1] = xp3NewDoubleSequence(NULL, 0);
    empty[2] = xp3NewBooleanSequence(NULL, 0);
    empty[3] = xp3NewStringSequence(NULL, 0);
    for (i = 0; i < 4; i++) {
        check((empty[i] != NULL) && (xp3SequenceLength(empty[i]) == 0),
              "no values give the empty sequence");
        check(xp3BindVariable(ctx, NULL, BAD_CAST "x", empty[i]) == 0,
              "$x bound");
        checkEval(sctx, ctx, "$x instance of empty-sequence()",
                  "boolean:true");
        xp3FreeSequence(empty[i]);
    }

    check(xp3NewIntegerSequence(NULL, 1) == NULL, "no integers");
    check(xp3NewDoubleSequence(NULL, 1) == NULL, "no doubles");
    check(xp3NewBooleanSequence(NULL, 1) == NULL, "no booleans");
    check(xp3NewStringSequence(NULL, 1) == NULL, "no strings");

    many = calloc(XP3_MAX_SEQUENCE_ITEMS + 1, sizeof(*many));
    if (many != NULL) {
        seq = xp3NewBooleanSequence(many, XP3_MAX_SEQUENCE_ITEMS + 1);
        ok = (seq == NULL);
        xp3FreeSequence(seq);
        check(ok, "more than 10 million values are rejected");
        free(many);
    }

done:
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(sctx);
}

/* An atomic sequence from lexical forms, described, or "error:CODE" */
static void
checkAtomicSequence(xp3AtomicType type, const char *first,
                    const char *second, const char *expected) {
    const xmlChar *lexicals[2];
    xp3Sequence *seq;
    xp3Error *err = NULL;
    char actual[256];

    lexicals[0] = BAD_CAST first;
    lexicals[1] = BAD_CAST second;
    seq = xp3NewAtomicSequence(type, lexicals, (second != NULL) ? 2 : 1,
                               &err);
    if (seq != NULL)
        describe(seq, actual, sizeof(actual));
    else
        snprintf(actual, sizeof(actual), "error:%s",
                 (err != NULL) ? (const char *) xp3ErrorCode(err) : "none");
    if (strcmp(actual, expected) != 0) {
        xp3TestFail("atomic sequence of %s\n  expected: %s\n"
                    "  actual:   %s", first, expected, actual);
    }
    check((seq == NULL) == (err != NULL), "an error exactly on failure");
    xp3FreeSequence(seq);
    xp3ErrorFree(err);
}

static void
testAtomicSequences(void) {
    const xmlChar *lexicals[1];
    const xmlChar *invalidUtf8[1];
    xp3Sequence *seq;
    xp3Error *err;
    int i;

    checkAtomicSequence(XP3_TYPE_DECIMAL, "1.50", " -2 ",
                        "decimal:1.5 decimal:-2");
    checkAtomicSequence(XP3_TYPE_UNTYPED_ATOMIC, "a", "",
                        "untypedAtomic:a untypedAtomic:");
    checkAtomicSequence(XP3_TYPE_STRING, " a ", NULL, "string: a ");
    checkAtomicSequence(XP3_TYPE_BOOLEAN, "1", "false",
                        "boolean:true boolean:false");
    checkAtomicSequence(XP3_TYPE_UNSIGNED_BYTE, "255", NULL,
                        "unsignedByte:255");
    checkAtomicSequence(XP3_TYPE_HEX_BINARY, "0aff", NULL, "hexBinary:0AFF");
    checkAtomicSequence(XP3_TYPE_ANY_URI, "urn:x", NULL, "anyURI:urn:x");
    checkAtomicSequence(XP3_TYPE_DECIMAL, "1.5", "x", "error:FORG0001");
    checkAtomicSequence(XP3_TYPE_POSITIVE_INTEGER, "0", NULL,
                        "error:FORG0001");
    checkAtomicSequence(XP3_TYPE_DATE, " 2026-11-05 ", "-0001-02-28Z",
                        "date:2026-11-05 date:-0001-02-28Z");
    checkAtomicSequence(XP3_TYPE_DAY_TIME_DURATION, "PT36H", NULL,
                        "dayTimeDuration:P1DT12H");
    checkAtomicSequence(XP3_TYPE_DATE, "2026-02-29", NULL,
                        "error:FORG0001");

    /* The message names the value and the type */
    lexicals[0] = BAD_CAST "x";
    err = NULL;
    seq = xp3NewAtomicSequence(XP3_TYPE_DECIMAL, lexicals, 1, &err);
    check((seq == NULL) &&
          xmlStrEqual(xp3ErrorNamespace(err), BAD_CAST XP3_ERR_NS) &&
          xmlStrEqual(xp3ErrorMessage(err),
                      BAD_CAST "\"x\" is not a valid xs:decimal"),
          "the message of an invalid value");
    xp3ErrorFree(err);
    check(xp3NewAtomicSequence(XP3_TYPE_DECIMAL, lexicals, 1, NULL) == NULL,
          "an invalid value without an error argument");

    /* Invalid arguments: NULL, and no error */
    invalidUtf8[0] = BAD_CAST "\xC3";
    err = xp3ErrorNoMemory();
    check((xp3NewAtomicSequence(XP3_TYPE_ANY_ATOMIC, lexicals, 1, &err) ==
           NULL) && (err == NULL), "xs:anyAtomicType is abstract");
    check((xp3NewAtomicSequence(XP3_TYPE_NOTATION, lexicals, 1, &err) ==
           NULL) && (err == NULL), "xs:NOTATION is abstract");
    check((xp3NewAtomicSequence((xp3AtomicType) 99, lexicals, 1, &err) ==
           NULL) && (err == NULL), "an unknown type");
    check((xp3NewAtomicSequence(XP3_TYPE_STRING, NULL, 1, &err) == NULL) &&
          (err == NULL), "no lexical forms");
    check((xp3NewAtomicSequence(XP3_TYPE_STRING, invalidUtf8, 1, &err) ==
           NULL) && (err == NULL), "a lexical form that isn't UTF-8");
    check((xp3NewAtomicSequence(XP3_TYPE_STRING, lexicals,
                                (size_t) XP3_MAX_SEQUENCE_ITEMS + 1, &err) ==
           NULL) && (err == NULL), "more than 10 million values");
    lexicals[0] = NULL;
    check((xp3NewAtomicSequence(XP3_TYPE_STRING, lexicals, 1, &err) ==
           NULL) && (err == NULL), "a NULL lexical form");
    seq = xp3NewAtomicSequence(XP3_TYPE_STRING, NULL, 0, &err);
    check((seq != NULL) && (xp3SequenceLength(seq) == 0) && (err == NULL),
          "no values give the empty sequence");
    xp3FreeSequence(seq);

    /* Allocation failures: NULL with NO_MEMORY */
    if (!xp3TestAllocInstall()) {
        xp3TestSkip("this libxml2 ignores xmlMemSetup()");
        xp3TestAllocRestore();
        return;
    }
    for (i = 0; i < 1000; i++) {
        const xmlChar *two[2];
        char actual[128];

        two[0] = BAD_CAST "2.50";
        two[1] = BAD_CAST "x";
        err = NULL;
        xp3TestAllocFailAt(i);
        seq = xp3NewAtomicSequence(XP3_TYPE_DECIMAL, two, 1, &err);
        if (!xp3TestAllocFailed()) {
            xp3TestAllocFailAt(-1);
            describe(seq, actual, sizeof(actual));
            check(strcmp(actual, "decimal:2.5") == 0,
                  "an atomic sequence made after allocation failures");
            xp3FreeSequence(seq);
            /* An invalid value: its error, or NO_MEMORY */
            xp3TestAllocFailAt(i);
            seq = xp3NewAtomicSequence(XP3_TYPE_DECIMAL, two, 2, &err);
            xp3TestAllocFailAt(-1);
            check((seq == NULL) &&
                  (xmlStrEqual(xp3ErrorCode(err), BAD_CAST "FORG0001") ||
                   xmlStrEqual(xp3ErrorCode(err), BAD_CAST "NO_MEMORY")),
                  "an invalid value under allocation failures");
            xp3ErrorFree(err);
            break;
        }
        xp3TestAllocFailAt(-1);
        check((seq == NULL) &&
              xmlStrEqual(xp3ErrorCode(err), BAD_CAST "NO_MEMORY"),
              "a failed allocation is NO_MEMORY");
        xp3ErrorFree(err);
    }
    check((i > 0) && (i < 1000), "atomic sequence failure points exercised");
    xp3TestAllocRestore();
}

/*
 * Build every kind of sequence and read a decimal as a double, which
 * allocates. Returns 1 if all of it succeeded.
 */
static int
bindingWork(const xp3Sequence *decimal) {
    const int64_t integers[3] = { 1, -2, INT64_MAX };
    const double doubles[3] = { 1.5, NAN, -0.0 };
    const int booleans[3] = { 0, 1, 2 };
    const xmlChar *strs[3];
    xp3Sequence *seqs[4];
    double number = 0;
    size_t i;
    int ok;

    strs[0] = BAD_CAST "a";
    strs[1] = BAD_CAST "b";
    strs[2] = BAD_CAST "c";
    seqs[0] = xp3NewIntegerSequence(integers, 3);
    seqs[1] = xp3NewDoubleSequence(doubles, 3);
    seqs[2] = xp3NewBooleanSequence(booleans, 3);
    seqs[3] = xp3NewStringSequence(strs, 3);
    ok = (xp3SequenceDouble(decimal, 0, &number) == 0) && (number == 1.5);
    for (i = 0; i < 4; i++) {
        if (xp3SequenceLength(seqs[i]) != 3)
            ok = 0;
        xp3FreeSequence(seqs[i]);
    }
    return(ok);
}

static void
testBindingAllocationFailures(void) {
    xp3Sequence *decimal = evaluate(NULL, "1.5");
    int i;

    check(bindingWork(decimal), "binding work without failures");
    if (!xp3TestAllocInstall()) {
        xp3TestSkip("this libxml2 ignores xmlMemSetup()");
        xp3TestAllocRestore();
        xp3FreeSequence(decimal);
        return;
    }
    for (i = 0; i < 1000; i++) {
        int injected;
        int ok;

        xp3TestAllocFailAt(i);
        ok = bindingWork(decimal);
        injected = xp3TestAllocFailed();
        xp3TestAllocFailAt(-1);
        if (!injected) {
            check(ok, "binding work complete after allocation failures");
            break;
        }
        check(!ok, "a failed allocation fails the binding work");
    }
    check(i > 0 && i < 1000, "binding allocation failure points exercised");
    xp3TestAllocRestore();
    xp3FreeSequence(decimal);
}

/*
 * Function items through the API
 */

#define FN_NS "http://www.w3.org/2005/xpath-functions"
#define XS_NS "http://www.w3.org/2001/XMLSchema"

/* Read the name of a function item: ret, and the strings expected, or
 * NULL for none */
static void
checkFunctionName(const xp3Sequence *seq, size_t index, int ret,
                  const char *uri, const char *localName, const char *what) {
    const xmlChar *actualUri = BAD_CAST "unset";
    const xmlChar *actualLocal = BAD_CAST "unset";

    check((xp3SequenceFunctionName(seq, index, &actualUri,
                                   &actualLocal) == ret) &&
          xmlStrEqual(actualUri, BAD_CAST uri) &&
          xmlStrEqual(actualLocal, BAD_CAST localName), what);
}

/* The arity and name of function items, and of the other items */
static void
testFunctionItemNames(void) {
    xmlDocPtr doc = parseDoc(xp3TestDoc);
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3Sequence *seq = NULL;
    xp3Sequence *range = NULL;

    if ((doc == NULL) || (ctx == NULL)) {
        check(0, "function item test set up");
        goto done;
    }
    xp3SetContextNode(ctx, xmlDocGetRootElement(doc));
    seq = evaluate(ctx, "(abs#1, function($a, $b) { $a }, "
                   "substring(?, 2), xs:date#1, "
                   "function($f as function(item()) as item()) { $f }"
                   "(upper-case#1), 1, x[1], map { 1: 2 }, [3, 4])");
    range = evaluate(ctx, "1 to 3");
    check(xp3SequenceLength(seq) == 9, "function items to read");

    check(xp3SequenceItemKind(seq, 0) == XP3_ITEM_FUNCTION,
          "a function item");
    check(xp3SequenceFunctionArity(seq, 0) == 1, "arity of abs#1");
    check(xp3SequenceFunctionArity(seq, 1) == 2, "arity of an inline one");
    check(xp3SequenceFunctionArity(seq, 2) == 1,
          "arity of a partial application");
    check(xp3SequenceFunctionArity(seq, 4) == 1, "arity of a coerced one");
    check(xp3SequenceFunctionArity(seq, 5) == -1, "an atomic value has none");
    check(xp3SequenceFunctionArity(seq, 6) == -1, "a node has none");
    check(xp3SequenceFunctionArity(seq, 7) == 1, "a map has arity 1");
    check(xp3SequenceFunctionArity(seq, 8) == 1, "an array has arity 1");
    check(xp3SequenceFunctionArity(seq, 9) == -1, "none past the end");
    check(xp3SequenceFunctionArity(range, 0) == -1, "none in a range");
    check(xp3SequenceFunctionArity(NULL, 0) == -1, "none in NULL");

    checkFunctionName(seq, 0, 1, FN_NS, "abs", "name of abs#1");
    checkFunctionName(seq, 1, 0, NULL, NULL, "an inline function has none");
    checkFunctionName(seq, 2, 0, NULL, NULL,
                      "a partial application has none");
    checkFunctionName(seq, 3, 1, XS_NS, "date", "name of a constructor");
    checkFunctionName(seq, 4, 1, FN_NS, "upper-case",
                      "a coerced function has the name of its original");
    checkFunctionName(seq, 5, -1, NULL, NULL, "an atomic value has none");
    checkFunctionName(seq, 6, -1, NULL, NULL, "a node has none");
    checkFunctionName(seq, 7, 0, NULL, NULL, "a map has no name");
    checkFunctionName(seq, 8, 0, NULL, NULL, "an array has no name");
    checkFunctionName(seq, 9, -1, NULL, NULL, "none past the end");
    checkFunctionName(NULL, 0, -1, NULL, NULL, "none in NULL");
    check(xp3SequenceFunctionName(seq, 0, NULL, NULL) == 1,
          "a name without the strings");

done:
    xp3FreeSequence(range);
    xp3FreeSequence(seq);
    xp3FreeDynamicContext(ctx);
    xmlFreeDoc(doc);
}

/* Call a function item and check the result, or "error:CODE" */
static void
checkCall(const xp3Sequence *seq, size_t index, xp3DynamicContext *ctx,
          xp3Sequence **args, size_t count, const char *expected) {
    xp3Error *err = NULL;
    xp3Sequence *result;
    char actual[256];

    result = xp3CallFunction(seq, index, ctx, args, count, &err);
    if (result != NULL)
        describe(result, actual, sizeof(actual));
    else if (err != NULL)
        snprintf(actual, sizeof(actual), "error:%s",
                 (const char *) xp3ErrorCode(err));
    else
        snprintf(actual, sizeof(actual), "no result and no error");
    if (strcmp(actual, expected) != 0)
        xp3TestFail("call of item %lu\n  expected: %s\n  actual:   %s",
                    (unsigned long) index, expected, actual);
    xp3FreeSequence(result);
    xp3ErrorFree(err);
}

/*
 * xp3CallFunction: the arguments are converted, and what an item
 * captured stays with it after its expression and the dynamic context
 * of its evaluation are freed
 */
static void
testCallFunction(void) {
    const int64_t two = 2;
    const int64_t many = 100;
    const xmlChar *strs[2];
    xmlDocPtr doc = parseDoc(xp3TestDoc);
    xp3DynamicContext *made = xp3NewDynamicContext();
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3StaticContext *sctx = xp3NewStaticContext();
    xp3Sequence *seq = NULL;
    xp3Sequence *rec = NULL;
    xp3Sequence *args[3];

    strs[0] = BAD_CAST "a";
    strs[1] = BAD_CAST "b";
    args[0] = xp3NewIntegerSequence(&two, 1);
    args[1] = xp3NewStringSequence(strs, 2);
    args[2] = xp3NewIntegerSequence(&many, 1);
    if ((doc == NULL) || (made == NULL) || (ctx == NULL) || (sctx == NULL) ||
        (args[0] == NULL) || (args[1] == NULL) || (args[2] == NULL) ||
        (xp3SetContextNode(made, xmlDocGetRootElement(doc)) < 0) ||
        (xp3SetCurrentDateTime(made, BAD_CAST "2020-01-01T00:00:00Z") < 0) ||
        (xp3SetCurrentDateTime(ctx, BAD_CAST "2030-01-01T00:00:00Z") < 0) ||
        (xp3DeclareVariable(sctx, NULL, BAD_CAST "f") < 0)) {
        check(0, "call test set up");
        goto done;
    }
    /* evaluate() frees the expression before the calls */
    seq = evaluate(made, "(function($a as xs:integer, $b) { $a + count($b) },"
                   " name#0, concat(?, '!'), "
                   "let $k := 10 return function($n) { $n * $k }, "
                   "current-dateTime#0, x[1] ! function() { . }, 1, "
                   "xs:integer#1, map { 2: 'two' }, [10, 20])");
    rec = evaluate(made, "function($f, $n) { if ($n eq 0) then 0 "
                   "else $f($f, $n - 1) }");
    xp3FreeDynamicContext(made);
    made = NULL;
    check(xp3SequenceLength(seq) == 10, "items to call");

    checkCall(seq, 0, ctx, args, 2, "integer:4");
    checkCall(seq, 0, NULL, args, 2, "integer:4");
    checkCall(seq, 0, ctx, args + 1, 2, "error:XPTY0004");
    checkCall(seq, 0, ctx, args, 1, "error:XPTY0004");
    checkCall(seq, 0, ctx, args, 3, "error:XPTY0004");
    checkCall(seq, 6, ctx, args, 1, "error:XPTY0004");
    checkCall(seq, 10, ctx, args, 1, "error:XPTY0004");
    checkCall(NULL, 0, ctx, args, 1, "error:XPTY0004");
    checkCall(seq, 1, ctx, NULL, 0, "string:r");
    checkCall(seq, 2, ctx, args, 1, "string:2!");
    checkCall(seq, 2, ctx, args + 1, 1, "error:XPTY0004");
    checkCall(seq, 3, ctx, args, 1, "integer:20");
    /* The clock of the evaluation that made the item, not ctx's */
    checkCall(seq, 4, ctx, NULL, 0, "dateTimeStamp:2020-01-01T00:00:00Z");
    /* The focus is absent in the body of an inline function */
    checkCall(seq, 5, ctx, NULL, 0, "error:XPDY0002");
    checkCall(seq, 7, ctx, args + 1, 1, "error:XPTY0004");
    checkCall(seq, 7, ctx, args + 2, 1, "integer:100");
    /* A map and an array are functions of one argument */
    checkCall(seq, 8, ctx, args, 1, "string:two");
    checkCall(seq, 8, ctx, args + 2, 1, "");
    checkCall(seq, 8, ctx, args + 1, 1, "error:XPTY0004");
    checkCall(seq, 8, ctx, args, 2, "error:XPTY0004");
    checkCall(seq, 9, ctx, args, 1, "integer:20");
    checkCall(seq, 9, ctx, args + 2, 1, "error:FOAY0001");
    checkCall(seq, 9, ctx, args + 1, 1, "error:XPTY0004");
    checkCall(seq, 9, ctx, NULL, 0, "error:XPTY0004");

    /* A NULL argument */
    {
        xp3Sequence *withNull[2];

        withNull[0] = args[0];
        withNull[1] = NULL;
        checkCall(seq, 0, ctx, withNull, 2, "error:XPTY0004");
    }

    /* The depth limit of ctx bounds the call */
    {
        xp3Sequence *recArgs[2];

        recArgs[0] = rec;
        recArgs[1] = args[0];
        checkCall(rec, 0, ctx, recArgs, 2, "integer:0");
        recArgs[1] = args[2];
        check(xp3SetMaxDepth(ctx, 50) == 0, "depth limit set");
        checkCall(rec, 0, ctx, recArgs, 2, "error:XPDY0130");
        check(xp3SetMaxDepth(ctx, 1000) == 0, "depth limit raised");
        checkCall(rec, 0, ctx, recArgs, 2, "integer:0");
    }

    /* A function item bound to a variable of another expression */
    check(xp3BindVariable(ctx, NULL, BAD_CAST "f", seq) == 0,
          "function items bound");
    checkEval(sctx, ctx, "$f[4](3), $f[2](), $f[3]('x'), "
              "$f[1](1, $f) instance of xs:integer",
              "integer:30 string:r string:x! boolean:true");
    checkEval(sctx, ctx, "function-name($f[2]), function-arity($f[1])",
              "QName:fn:name integer:2");

done:
    xp3FreeSequence(args[0]);
    xp3FreeSequence(args[1]);
    xp3FreeSequence(args[2]);
    xp3FreeSequence(rec);
    xp3FreeSequence(seq);
    xp3FreeStaticContext(sctx);
    xp3FreeDynamicContext(ctx);
    xp3FreeDynamicContext(made);
    xmlFreeDoc(doc);
}

/* Evaluate expr with $f bound to f */
static xp3Sequence *
evaluateBound(const xp3Expr *expr, xp3Sequence *f) {
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3Sequence *seq = NULL;

    if ((ctx != NULL) && (xp3BindVariable(ctx, NULL, BAD_CAST "f", f) == 0))
        seq = xp3Evaluate(expr, ctx, NULL);
    xp3FreeDynamicContext(ctx);
    return(seq);
}

/* Evaluate text with $f bound to f; the expression is freed before
 * the result is used */
static xp3Sequence *
evaluateWithF(const xp3StaticContext *sctx, xp3Sequence *f,
              const char *text) {
    xp3Expr *expr = xp3Compile(sctx, BAD_CAST text, NULL);
    xp3Sequence *seq = evaluateBound(expr, f);

    xp3FreeExpr(expr);
    return(seq);
}

/*
 * Constants belong to their expression. What a function item of one
 * expression keeps from another is copied, so the items stay whole
 * whichever expression is freed first: in each case the items of the
 * first expression, and both expressions, are freed before the item of
 * the second is called.
 */
static void
testCrossExpressionCaptures(void) {
    const xmlChar *str = BAD_CAST "x";
    xp3StaticContext *sctx = xp3NewStaticContext();
    xp3Sequence *arg = xp3NewStringSequence(&str, 1);
    xp3Sequence *f[6];
    xp3Sequence *g[6];
    int i;

    for (i = 0; i < 6; i++) {
        f[i] = NULL;
        g[i] = NULL;
    }
    if ((sctx == NULL) || (arg == NULL) ||
        (xp3DeclareVariable(sctx, NULL, BAD_CAST "f") < 0)) {
        check(0, "cross-expression test set up");
        goto done;
    }
    /* A constant of the first, captured by an item of the second */
    f[0] = evaluate(NULL, "let $x := concat('constant ', 'of A') "
                    "return function() { $x }");
    g[0] = evaluateWithF(sctx, f[0], "let $v := $f() return function() "
                         "{ $v }");
    /* A constant of the second, fixed in a partial application made by
     * an item of the first */
    f[1] = evaluate(NULL, "function($s) { concat(?, $s) }");
    g[1] = evaluateWithF(sctx, f[1], "$f('constant of B')");
    /* A constant QName of the second, the name of the item that
     * function-lookup of the first returns */
    f[2] = evaluate(NULL, "function-lookup#2");
    g[2] = evaluateWithF(sctx, f[2], "$f(xs:QName('fn:true'), 0)");
    /* A constant of the second, the focus of a named function
     * reference of the first */
    f[3] = evaluate(NULL, "function($s) { $s ! string-length#0 }");
    g[3] = evaluateWithF(sctx, f[3], "$f('constant of B')");
    /* A constant of the second, captured by an inline function that
     * an item of the first makes */
    f[4] = evaluate(NULL, "function($s) { function() { $s } }");
    g[4] = evaluateWithF(sctx, f[4], "$f('constant of B')");
    /* A constant of the first, a fixed argument of its partial
     * application of an item of a third, of which the second makes
     * one, from the item of the third */
    f[5] = evaluate(NULL, "function($a, $b, $c) { $a || $b || $c }");
    g[5] = evaluateWithF(sctx, f[5], "$f(?, concat('constant ', "
                         "'of A'), ?)");
    xp3FreeSequence(f[5]);
    f[5] = g[5];
    g[5] = evaluateWithF(sctx, f[5], "$f(?, '!')");
    for (i = 0; i < 6; i++) {
        xp3FreeSequence(f[i]);
        f[i] = NULL;
    }

    checkCall(g[0], 0, NULL, NULL, 0, "string:constant of A");
    checkCall(g[1], 0, NULL, &arg, 1, "string:xconstant of B");
    checkFunctionName(g[2], 0, 1, FN_NS, "true",
                      "the name from a freed expression");
    checkCall(g[2], 0, NULL, NULL, 0, "boolean:true");
    checkCall(g[3], 0, NULL, NULL, 0, "integer:13");
    checkCall(g[4], 0, NULL, NULL, 0, "string:constant of B");
    checkCall(g[5], 0, NULL, &arg, 1, "string:xconstant of A!");

done:
    for (i = 0; i < 6; i++) {
        xp3FreeSequence(f[i]);
        xp3FreeSequence(g[i]);
    }
    xp3FreeSequence(arg);
    xp3FreeStaticContext(sctx);
}

/*
 * A partial application made by one expression, over an item of
 * another, and called from that other one: its fixed argument, a
 * constant of the first, reaches a closure that the item makes, and
 * outlives the first expression
 */
static void
testPartialOfAnotherExpression(void) {
    xp3StaticContext *sctx = xp3NewStaticContext();
    xp3Sequence *empty = xp3NewIntegerSequence(NULL, 0);
    xp3Expr *expr = NULL;
    xp3Sequence *item = NULL;
    xp3Sequence *partial = NULL;
    xp3Sequence *closure = NULL;

    if ((sctx == NULL) || (empty == NULL) ||
        (xp3DeclareVariable(sctx, NULL, BAD_CAST "f") < 0)) {
        check(0, "partial application test set up");
        goto done;
    }
    expr = xp3Compile(sctx, BAD_CAST "if (exists($f)) then $f('!') else "
                      "function($a, $b) { function() { $a || $b } }", NULL);
    item = evaluateBound(expr, empty);
    partial = evaluateWithF(sctx, item, "$f(?, concat('constant ', "
                            "'of X'))");
    closure = evaluateBound(expr, partial);
    xp3FreeSequence(partial);
    partial = NULL;
    checkCall(closure, 0, NULL, NULL, 0, "string:!constant of X");

done:
    xp3FreeSequence(closure);
    xp3FreeSequence(partial);
    xp3FreeSequence(item);
    xp3FreeExpr(expr);
    xp3FreeSequence(empty);
    xp3FreeStaticContext(sctx);
}

/*
 * A function item keeps the constants of its own expression as they
 * are: making a closure and a partial application over a constant of
 * 200 strings, and a reference with a constant focus, takes a few
 * allocations and steps each, not a copy of the strings.
 */
static void
testCapturedConstants(void) {
    xp3StaticContext *sctx = xp3NewStaticContext();
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3Expr *expr = NULL;
    char text[3000];
    size_t used;
    int i;
    int alloc10;
    int alloc20;
    uint64_t steps10;
    uint64_t steps20;

    if ((sctx == NULL) || (ctx == NULL) ||
        (xp3DeclareVariable(sctx, NULL, BAD_CAST "n") < 0)) {
        check(0, "captured constants test set up");
        goto done;
    }
    used = (size_t) snprintf(text, sizeof(text), "let $c := ('s0'");
    for (i = 1; i < 200; i++)
        used += (size_t) snprintf(text + used, sizeof(text) - used,
                                  ", 's%d'", i);
    snprintf(text + used, sizeof(text) - used, ") return count((1 to $n) "
             "! (function() { $c }, subsequence($c, ?), "
             "'focus' ! string-length#0))");
    expr = xp3Compile(sctx, BAD_CAST text, NULL);
    if ((expr == NULL) || (bindInteger(ctx, "n", 10) < 0)) {
        check(0, "captured constants expression compiled");
        goto done;
    }
    steps10 = stepsTaken(expr, ctx);
    if (bindInteger(ctx, "n", 20) < 0) {
        check(0, "captured constants bound");
        goto done;
    }
    steps20 = stepsTaken(expr, ctx);
    check(steps20 - steps10 < 10 * 50, "the constant isn't copied for "
          "steps");
    if (!xp3TestAllocInstall()) {
        xp3TestSkip("this libxml2 ignores xmlMemSetup()");
        xp3TestAllocRestore();
        goto done;
    }
    alloc20 = allocationsMade(expr, ctx);
    if (bindInteger(ctx, "n", 10) < 0) {
        check(0, "captured constants bound again");
        xp3TestAllocRestore();
        goto done;
    }
    alloc10 = allocationsMade(expr, ctx);
    xp3TestAllocRestore();
    /* A copy would take 200 allocations for the strings alone, for
     * each of the three items */
    check((alloc10 > 0) && (alloc20 - alloc10 < 10 * 100),
          "the constant isn't copied");

done:
    xp3FreeExpr(expr);
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(sctx);
}

/*
 * Random paths, optimized and not
 *
 * Constant folding, the sorted flags and the //x rewrite must never
 * change a result. Random documents and random path expressions from a
 * small grammar are evaluated with and without optimizing, and the
 * descriptions of the results, or the error codes, must be the same.
 */

#define XP3_RANDOM_DOCS 300
#define XP3_RANDOM_EXPRS 100

/*
 * The random numbers come from a linear congruential generator of our
 * own, not rand(), whose numbers differ between C libraries: the same
 * seed gives the same documents and expressions on every platform, so
 * a failure in CI can be reproduced anywhere. The multiplier and
 * increment are those of Knuth's MMIX (The Art of Computer
 * Programming, vol. 2, 3.3.4). With a modulus of 2^64, an odd
 * increment and a multiplier that is 1 modulo 4, the generator runs
 * through all 2^64 states before repeating (the Hull-Dobell theorem).
 * The low bits of such a generator repeat with short periods, so
 * pathRandom() uses the high ones. Each document starts from its own
 * seed, its index plus one.
 */
static uint64_t pathRandomState;

static unsigned
pathRandom(unsigned limit) {
    pathRandomState = pathRandomState * UINT64_C(6364136223846793005) +
                      UINT64_C(1442695040888963407);
    return((unsigned) (pathRandomState >> 33) % limit);
}

/* Two names, so that elements of one name often nest */
static const char *const xp3PathNames[] = { "a", "b" };

/* Append to a buffer; on overflow the buffer stays as it was */
static void
appendTo(char *out, size_t size, const char *text) {
    size_t used = strlen(out);

    if (used + strlen(text) < size)
        memcpy(out + used, text, strlen(text) + 1);
}

/* A random element with attributes, text, comments and children */
static void
randomElement(char *out, size_t size, int depth) {
    const char *name = xp3PathNames[pathRandom(2)];
    unsigned children = (depth < 2) ? 2 + pathRandom(3) :
                        (depth < 5) ? pathRandom(4) : 0;
    unsigned i;

    appendTo(out, size, "<");
    appendTo(out, size, name);
    if (pathRandom(2) == 0)
        appendTo(out, size, (pathRandom(2) == 0) ? " id='i1'" : " id='i2'");
    if (pathRandom(3) == 0)
        appendTo(out, size, " k='v'");
    appendTo(out, size, ">");
    for (i = 0; i < children; i++) {
        switch (pathRandom(8)) {
            case 0:
                appendTo(out, size, "x");
                break;
            case 1:
                appendTo(out, size, "<!--c-->");
                break;
            case 2:
                appendTo(out, size, "<?p d?>");
                break;
            default:
                randomElement(out, size, depth + 1);
                break;
        }
    }
    appendTo(out, size, "</");
    appendTo(out, size, name);
    appendTo(out, size, ">");
}

/* Axes for elements and other children, weighted toward those whose
 * order after several nodes is hard: siblings and descendants. The
 * attribute axis has tests of its own. */
static const char *const xp3PathAxes[] = {
    "child::", "descendant::", "descendant-or-self::", "self::",
    "parent::", "ancestor::", "ancestor-or-self::", "following-sibling::",
    "preceding-sibling::", "following::", "preceding::", "", "", "",
    "following-sibling::", "descendant::", "preceding-sibling::"
};

#define XP3_PATH_AXES (sizeof(xp3PathAxes) / sizeof(xp3PathAxes[0]))

/* Tests, weighted toward those that match many nodes */
static const char *const xp3PathTests[] = {
    "a", "b", "*", "*", "node()", "node()", "a", "b", "text()", "comment()"
};

#define XP3_PATH_TESTS (sizeof(xp3PathTests) / sizeof(xp3PathTests[0]))

static const char *const xp3PathAttributes[] = { "@id", "@k", "@*" };

/* Predicates that depend on position, that don't, and constant ones,
 * among them constant ranges and constant operands of and and or */
static const char *const xp3PathPredicates[] = {
    "[1]", "[2]", "[@id]", "[@id = 'i1']", "[a]", "[. = 'x']",
    "[@k = 'v' or b]", "[1 = 1]", "[1 + 1]", "[(1, 2)]",
    "[. instance of element()]", "[*[1]]", "[3 - 2]", "[0]",
    "[if (1) then 1 else 2]", "[1 = 2 and a]", "[1 = 1 or a]",
    "[a and 0]", "[a or 1]", "[if (0 to 0) then 1 else 2]",
    "[if (1 to 1) then a else b]", "[(0 to 0) or b]", "[(1 to 1) and b]",
    "[a and (1 to 1)]", "[b or (0 to 0)]"
};

#define XP3_PATH_PREDICATES \
    (sizeof(xp3PathPredicates) / sizeof(xp3PathPredicates[0]))

/* A step: mostly an element axis, sometimes . or .. or an attribute,
 * with no predicate half of the time and rarely two */
static void
randomStep(char *out, size_t size, int last) {
    unsigned choice = pathRandom(12);
    unsigned predicates = (choice < 8) ? 0 : (choice < 11) ? 1 : 2;
    unsigned i;

    switch (pathRandom(14)) {
        case 0:
            appendTo(out, size, ".");
            return;
        case 1:
            appendTo(out, size, "..");
            return;
        case 2:
            /* Attributes have no children: only at the end */
            if (last) {
                appendTo(out, size, xp3PathAttributes[pathRandom(3)]);
                break;
            }
            /* Fall through */
        default:
            appendTo(out, size, xp3PathAxes[pathRandom(XP3_PATH_AXES)]);
            appendTo(out, size, xp3PathTests[pathRandom(XP3_PATH_TESTS)]);
            break;
    }
    for (i = 0; i < predicates; i++)
        appendTo(out, size,
                 xp3PathPredicates[pathRandom(XP3_PATH_PREDICATES)]);
}

static void
randomPath(char *out, size_t size) {
    unsigned steps = 1 + pathRandom(3);
    unsigned i;

    switch (pathRandom(4)) {
        case 0:
            appendTo(out, size, "/");
            break;
        case 1:
            appendTo(out, size, "//");
            break;
        default:
            break;
    }
    for (i = 0; i < steps; i++) {
        if (i > 0)
            appendTo(out, size, (pathRandom(3) == 0) ? "//" : "/");
        randomStep(out, size, i + 1 == steps);
    }
}

/* Two steps that each give several nodes, then a sibling or
 * descendant step: where wrongly skipping the sort shows */
static const char *const xp3PathSiblingSteps[] = {
    "following-sibling::", "preceding-sibling::", "descendant::", "child::",
    "following-sibling::", "descendant-or-self::"
};

static void
randomSiblingPath(char *out, size_t size) {
    unsigned i;

    appendTo(out, size, (pathRandom(2) == 0) ? "*" : "//*");
    for (i = 0; i < 2; i++) {
        appendTo(out, size, "/");
        appendTo(out, size, xp3PathSiblingSteps[pathRandom(6)]);
        appendTo(out, size, (pathRandom(2) == 0) ? "*" : "node()");
    }
}

static void
randomPathExpr(char *out, size_t size) {
    out[0] = 0;
    if (pathRandom(5) == 0) {
        randomSiblingPath(out, size);
        return;
    }
    switch (pathRandom(6)) {
        case 0:
            randomPath(out, size);
            appendTo(out, size, " | ");
            randomPath(out, size);
            break;
        case 1:
            appendTo(out, size, "(");
            randomPath(out, size);
            appendTo(out, size, ")");
            appendTo(out, size,
                 xp3PathPredicates[pathRandom(XP3_PATH_PREDICATES)]);
            break;
        case 2:
            randomPath(out, size);
            appendTo(out, size, "/(");
            randomPath(out, size);
            appendTo(out, size, ")");
            break;
        default:
            randomPath(out, size);
            break;
    }
}

/*
 * Number the nodes of a document in document order, in their _private
 * fields, so that results show which nodes they hold and in what
 * order, not just their names. Only the test's own documents are
 * numbered; the library never uses _private.
 */
static void
numberNodes(xmlDocPtr doc) {
    xmlNodePtr root = (xmlNodePtr) doc;
    xmlNodePtr node = NULL;
    intptr_t number = 0;

    while ((node = xp3AxisNext(XP3_AXIS_DESCENDANT_OR_SELF, root, node)) !=
           NULL) {
        xmlNodePtr attr = NULL;

        node->_private = (void *) ++number;
        while ((attr = xp3AxisNext(XP3_AXIS_ATTRIBUTE, node, attr)) != NULL)
            attr->_private = (void *) ++number;
    }
}

/* A result as node numbers and atomic values, or the error code */
static void
runNumbered(const xp3StaticContext *sctx, xp3DynamicContext *ctx,
            const char *expr, char *out, size_t size) {
    xp3Error *err = NULL;
    xp3Expr *compiled = xp3Compile(sctx, BAD_CAST expr, &err);
    xp3Sequence *result = NULL;
    size_t i;

    out[0] = 0;
    if (compiled != NULL)
        result = xp3Evaluate(compiled, ctx, &err);
    if (result == NULL) {
        snprintf(out, size, "error:%s", (const char *) xp3ErrorCode(err));
    } else {
        for (i = 0; i < xp3SequenceLength(result); i++) {
            xmlNodePtr node = xp3SequenceNode(result, i);
            char item[64];

            if (node != NULL) {
                snprintf(item, sizeof(item), " #%ld",
                         (long) (intptr_t) node->_private);
            } else {
                xmlChar *str = xp3SequenceStringValue(result, i);

                snprintf(item, sizeof(item), " %s",
                         (str != NULL) ? (const char *) str : "?");
                xmlFree(str);
            }
            appendTo(out, size, item);
        }
    }
    xp3FreeSequence(result);
    xp3FreeExpr(compiled);
    xp3ErrorFree(err);
}

/* A random element of a document, as another context node */
static xmlNodePtr
randomContext(xmlDocPtr doc) {
    xmlNodePtr root = (xmlNodePtr) doc;
    xmlNodePtr node = NULL;
    xmlNodePtr chosen = xmlDocGetRootElement(doc);

    while ((node = xp3AxisNext(XP3_AXIS_DESCENDANT, root, node)) != NULL) {
        if ((node->type == XML_ELEMENT_NODE) && (pathRandom(4) == 0))
            chosen = node;
    }
    return(chosen);
}

static void
testRandomPaths(void) {
    xp3StaticContext *plain = xp3NewStaticContext();
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    int docIndex;
    int compared = 0;
    int withNodes = 0;

    if ((plain == NULL) || (ctx == NULL)) {
        check(0, "random path contexts");
        goto done;
    }
    plain->noOptimize = 1;
    for (docIndex = 0;
         (docIndex < XP3_RANDOM_DOCS) && (xp3TestFailures() < 20);
         docIndex++) {
        char xml[16384];
        xmlDocPtr doc;
        int exprIndex;

        pathRandomState = (uint64_t) docIndex + 1;
        xml[0] = 0;
        randomElement(xml, sizeof(xml), 0);
        doc = xmlReadMemory(xml, (int) strlen(xml), "random.xml", NULL, 0);
        if (doc == NULL) {
            check(0, "random document parses");
            continue;
        }
        numberNodes(doc);
        for (exprIndex = 0; exprIndex < XP3_RANDOM_EXPRS; exprIndex++) {
            char expr[512];
            char optimized[4096];
            char unoptimized[4096];
            xmlNodePtr context;

            switch (exprIndex % 3) {
                case 0:
                    context = (xmlNodePtr) doc;
                    break;
                case 1:
                    context = xmlDocGetRootElement(doc);
                    break;
                default:
                    context = randomContext(doc);
                    break;
            }
            randomPathExpr(expr, sizeof(expr));
            xp3SetContextNode(ctx, context);
            runNumbered(NULL, ctx, expr, optimized, sizeof(optimized));
            runNumbered(plain, ctx, expr, unoptimized, sizeof(unoptimized));
            compared++;
            if (strchr(unoptimized, '#') != NULL)
                withNodes++;
            if (strcmp(optimized, unoptimized) != 0) {
                xp3TestFail("optimizing changes %s on %s\n"
                            "  optimized:   %s\n  unoptimized: %s", expr, xml,
                            optimized, unoptimized);
            }
        }
        xmlFreeDoc(doc);
    }
    check(compared == XP3_RANDOM_DOCS * XP3_RANDOM_EXPRS,
          "every random path compared");
    /*
     * Empty results always agree, so the generator must keep finding
     * nodes. About a third do: many of the rest are empty by nature,
     * such as ancestor:: from the document node. Fewer than a quarter
     * means the generator has drifted and tests little.
     */
    if (withNodes * 4 < compared) {
        xp3TestFail("only %d of %d random paths find nodes",
                    withNodes, compared);
    }

done:
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(plain);
}

/*
 * Allocation failures
 */

static const char *const xp3AllocExpr =
    "for $a in //x, $b in ($a/@id, $a/ancestor::*[1]) "
    "return ($b, (1, 'a', 2.5)[2], $v, (x[2], x[1])/., "
    "let $c := 1e0 return $c, some $d in (0, 1) satisfies $d)";

static const char *const xp3AllocExpected =
    "a:id string:a e:z e:x#x1 e:x#x1 e:x#x2 double:1 boolean:true "
    "e:r string:a e:z e:x#x1 e:x#x1 e:x#x2 double:1 boolean:true "
    "a:id string:a e:z e:x#x1 e:x#x1 e:x#x2 double:1 boolean:true "
    "e:r string:a e:z e:x#x1 e:x#x1 e:x#x2 double:1 boolean:true "
    "a:id string:a e:z e:x#x1 e:x#x1 e:x#x2 double:1 boolean:true "
    "e:z string:a e:z e:x#x1 e:x#x1 e:x#x2 double:1 boolean:true";

/*
 * Set up contexts, compile and evaluate. Returns the result, or NULL
 * with *code set to the error code.
 */
static const char *const xp3AllocOperators =
    "(1 + 2.5, 7 idiv 2, 1e0 div 4, 99999999999 * 99999999999, -1.5, "
    "'12' cast as xs:integer, 0.1e0 cast as xs:decimal, "
    "1.5e20 cast as xs:integer, 'TQ==' cast as xs:base64Binary, "
    "' a b ' cast as xs:NMTOKENS, '1' cast as xs:numeric, "
    "'x' castable as xs:integer, x[1] << x[2], x[1] is x[1], "
    "(x | z) except z, x intersect x[2], @a = 1, @a eq '1', 1 to 2, "
    "18446744073709551616 to 18446744073709551617, "
    "x instance of element()+, 1 treat as xs:integer)";

static const char *const xp3AllocOperatorsExpected =
    "decimal:3.5 integer:3 double:0.25 integer:9999999999800000000001 "
    "decimal:-1.5 integer:12 "
    "decimal:0.1000000000000000055511151231257827021181583404541015625 "
    "integer:150000000000000000000 "
    "base64Binary:TQ== NMTOKEN:a NMTOKEN:b double:1 boolean:false "
    "boolean:true boolean:true e:x#x1 e:x#x2 e:x#x2 boolean:true "
    "boolean:true integer:1 integer:2 integer:18446744073709551616 "
    "integer:18446744073709551617 boolean:true integer:1";

/* Function calls, the conversion rules, ||, ! and arrows */
static const char *const xp3AllocFunctions =
    "(count(x), exists(()), not(x), boolean('a'), string(x[1]), data(@a), "
    "number('1.5'), head(x), tail((1, 2, 3)), reverse(x), "
    "subsequence((1, 'a', 2), 2), remove((1, 2, 3), 2), "
    "insert-before((1, 2), 2, 'b'), exactly-one(1), zero-or-one(()), "
    "one-or-more(x)[1], x ! position(), 'a' || 1, x => count(), "
    "(1 to 3)[position() = last()], subsequence(x, @a), string(), "
    "number(), count(1 to 10000000000), subsequence(1 to 9, 8), "
    "remove($v, 1), reverse(1 to 2), "
    "count(-9223372036854775807 to 9223372036854775807))";

static const char *const xp3AllocFunctionsExpected =
    "integer:2 boolean:false boolean:false boolean:true string:one "
    "untypedAtomic:1 double:1.5 e:x#x1 integer:2 integer:3 e:x#x2 e:x#x1 "
    "string:a integer:2 integer:1 integer:3 integer:1 string:b integer:2 "
    "integer:1 e:x#x1 integer:1 integer:2 string:a1 integer:2 integer:3 "
    "e:x#x1 e:x#x2 string:onetwotail double:NaN integer:10000000000 "
    "integer:8 integer:9 e:x#x1 integer:2 integer:1 "
    "integer:18446744073709551615";

/* The aggregate functions */
static const char *const xp3AllocAggregate =
    "(sum((1, 2.5, @a)), sum((), 'z'), sum(1 to 10000000000), "
    "avg((1, 2)), avg(-3 to 4), min((3, xs:float(2))), max((@a, 0)), "
    "min(1 to 5), max((true(), false())), sum((1, 2), ()))";

static const char *const xp3AllocAggregateExpected =
    "double:4.5 string:z integer:50000000005000000000 decimal:1.5 "
    "decimal:0.5 float:2 double:1 integer:1 boolean:true integer:3";

/* The string and URI functions and the collations, with searches for
 * strings longer than the table that fits on the stack, and a call
 * with more arguments than fit on the stack */
static const char *const xp3AllocStrings =
    "(concat('a', 1, x[1]), string-join(1 to 3, '-'), "
    "concat(x[1], 'b', 'c', 'd', 'e', 'f', 'g', 'h', 'i'), "
    "string-join((), 'x'), substring('12345', 2, 2), string-length(x[2]), "
    "normalize-space(' a  b '), normalize-space(), "
    "translate('abcabc', 'ab', 'B'), compare('a', 'b'), "
    "codepoint-equal('a', 'a'), codepoints-to-string((65, 66)), "
    "string-to-codepoints('ab'), contains-token(('a b', 'c'), ' c '), "
    "tokenize(' a b '), substring-before('abc', 'b'), "
    "substring-after('abc', 'b'), starts-with('abc', 'ab'), "
    "ends-with('abc', 'bc'), contains(x[1], 'n'), "
    "contains(string-join(for $i in 1 to 40 return 'ab'), "
    "string-join(for $i in 1 to 35 return 'ab')), "
    "contains(string-join(for $i in 1 to 40 return 'aB'), "
    "string-join(for $i in 1 to 35 return 'Ab'), " HTML_ASCII "), "
    "compare('A', 'a', " HTML_ASCII "), "
    "compare('a', 'B', " UCA "?lang=en;strength=primary'), "
    "encode-for-uri('a b\xc3\xa9'), iri-to-uri('a b'), "
    "escape-html-uri('\xc3\xa9x'), default-collation())";

static const char *const xp3AllocStringsExpected =
    "string:a1one string:1-2-3 string:onebcdefghi string: string:23 "
    "integer:3 string:a b "
    "string:onetwotail string:BcBc integer:-1 boolean:true string:AB "
    "integer:97 integer:98 boolean:true string:a string:b string:a "
    "string:c boolean:true boolean:true boolean:true boolean:true "
    "boolean:true integer:0 integer:1 string:a%20b%C3%A9 string:a%20b "
    "string:%C3%A9x "
    "string:http://www.w3.org/2005/xpath-functions/collation/codepoint";

/* The case mappings and normalization, with results that grow, and a
 * run of combining marks longer than a segment kept on the stack */
static const char *const xp3AllocUnicode =
    "(upper-case('stra\xc3\x9f" "e'), lower-case(x[1]), "
    "string-length(upper-case(string-join(for $i in 1 to 100 "
    "return '\xc3\x9f'))), normalize-unicode('A\xcc\x8a') eq '\xc3\x85', "
    "normalize-unicode('\xef\xac\x81', 'NFKC'), "
    "string-length(normalize-unicode('a' || string-join(for $i in 1 to 40 "
    "return '\xcc\x81\xcc\xa3'), 'NFD')), normalize-unicode((), 'x'))";

static const char *const xp3AllocUnicodeExpected =
    "string:STRASSE string:one integer:200 boolean:true string:fi "
    "integer:81 string:";

/* The regular expression functions, with a pattern compiled once for
 * a loop, a back-reference for the backtracking matcher, and a program
 * too large to build */
static const char *const xp3AllocMatches =
    "(matches(x[1], 'o.e'), matches(x[2], '^(t)w\\1?o', 'i'), "
    "for $i in 1 to 3 return matches(string($i), '[12]'), "
    "matches('aaa', 'a{2147483647}'))";

static const char *const xp3AllocMatchesExpected =
    "boolean:true boolean:true boolean:true boolean:true boolean:false "
    "boolean:false";

/* A result longer than the first buffer, and the q flag */
static const char *const xp3AllocReplace =
    "(replace(x[1], '(o)(n)?', '[$2$1]'), replace(x[2], 'w', '\\$', 'q'), "
    "string-length(replace(string-join(for $i in 1 to 40 return 'ab'), 'b', "
    "'cc')), replace(x[1], '(.)\\1|e', 'E'))";

static const char *const xp3AllocReplaceExpected =
    "string:[no]e string:t\\$o integer:120 string:onE";

static const char *const xp3AllocTokenize =
    "(tokenize(x[1], 'n'), count(tokenize(string-join(for $i in 1 to 40 "
    "return 'a,'), ',')), tokenize(x[2], '(w)\\1?'), tokenize((), 'a'))";

static const char *const xp3AllocTokenizeExpected =
    "string:o string:e integer:41 string:t string:o";

/* The functions that compare values in sequences, on xp3DeepDoc */
static const char *const xp3AllocCompare =
    "(distinct-values((1, 2.5, 2.5e0, 'a', 'A', xs:float(1), true())), "
    "count(distinct-values(((1 to 20) ! (. * 1.5), 30, 30e0, "
    "xs:float(30), 100000000000000000000))), "
    "distinct-values(('a', 'A'), " HTML_ASCII "), "
    "index-of((1, 'a', 1.0), 1), deep-equal(p/e, q/e), "
    "deep-equal(m/e, n/e), deep-equal(p/e, w/e, " HTML_ASCII "), "
    "min(('b', 'a')), max(('a', xs:anyURI('b'))), "
    "max(('a', 'B'), " HTML_ASCII "))";

static const char *const xp3AllocCompareExpected =
    "integer:1 decimal:2.5 string:a string:A boolean:true integer:21 "
    "string:a "
    "integer:1 integer:3 boolean:true boolean:true boolean:true "
    "string:a string:b string:B";

/* The names of nodes, on xp3NameDoc */
static const char *const xp3AllocNames =
    "(name(*[1]), local-name(@*[1]), namespace-uri(*[4]), node-name(*[1]), "
    "node-name(processing-instruction()), name(), node-name(), "
    "name(text()), namespace-uri(()))";

static const char *const xp3AllocNamesExpected =
    "string:p:e string:a anyURI:urn:d QName:p:e QName:t string:r QName:r "
    "string: anyURI:";

/* The shape of trees, on xp3TreeDoc */
static const char *const xp3AllocTree =
    "(root(), root(@a), has-children(), has-children(y[1]), "
    "innermost(reverse(.//x)), outermost((x//x, x/@b, .)), "
    "innermost((x/@b, x)))";

static const char *const xp3AllocTreeExpected =
    "d d boolean:true boolean:false e:x#x3 e:r a:b";

/* fn:path, on xp3PathDoc */
static const char *const xp3AllocPath =
    "(path(/), path(), path(@Q{urn:p}a), path(e[2]), path(text()[3]), "
    "comment() ! path(), path(processing-instruction('t')[2]), "
    "path(()))";

static const char *const xp3AllocPathExpected =
    "string:/ string:/Q{}r[1] string:/Q{}r[1]/@Q{urn:p}a "
    "string:/Q{}r[1]/Q{}e[2] string:/Q{}r[1]/text()[3] "
    "string:/Q{}r[1]/comment()[1] string:/Q{}r[1]/comment()[2] "
    "string:/Q{}r[1]/processing-instruction(t)[2]";

/* The namespaces of elements and fn:lang, on xp3NamespaceDoc */
static const char *const xp3AllocNamespaces =
    "(in-scope-prefixes(*:e/f), namespace-uri-for-prefix('p', *:e), "
    "namespace-uri-for-prefix((), .), lang('en'), lang('de', *:e/f/@a), "
    "lang('x', /))";

static const char *const xp3AllocNamespacesExpected =
    "string:s string:p string:xml anyURI:urn:q anyURI:urn:d boolean:true "
    "boolean:true boolean:false";

/*
 * fn:base-uri, on xp3UriDoc read from test.xml. Before libxml2 2.13 a
 * failed allocation in xmlNodeGetBase() can't be told from no base, so
 * it gives the empty sequence and this loop runs from 2.13 on only.
 */
#if LIBXML_VERSION >= 21300
static const char *const xp3AllocBaseUri =
    "(base-uri(/), base-uri(), base-uri(e/@b), base-uri(f/g), "
    "base-uri(()))";

static const char *const xp3AllocBaseUriExpected =
    "anyURI:test.xml anyURI:sub/ anyURI:sub/x/y.xml "
    "anyURI:http://example.com/abs/rel/";
#endif

/* fn:document-uri and fn:generate-id, on xp3UriDoc read from
 * test.xml */
static const char *const xp3AllocIds =
    "(document-uri(/), document-uri(), generate-id(e), generate-id(), "
    "generate-id(e), generate-id(()), (e/node(), @a) ! generate-id(.))";

static const char *const xp3AllocIdsExpected =
    "anyURI:test.xml string:id5 string:id2 string:id5 string: string:id8 "
    "string:id9 string:id10 string:id3";

/* The functions on numeric values */
static const char *const xp3AllocNumeric =
    "(abs(-1.5), abs(xs:byte(-2)), abs(@a), ceiling(-0.5e0), floor(1.5), "
    "round(2.5), round(1234, -2), round(35.425e0, 2), "
    "round(xs:float('0.05'), 1), round-half-to-even(2.5), "
    "round-half-to-even(12350e0, -2), round(-0.04e0, 1))";

static const char *const xp3AllocNumericExpected =
    "decimal:1.5 integer:2 double:1 double:-0 decimal:1 decimal:3 "
    "integer:1200 double:35.42 float:0.1 decimal:2 double:12400 double:-0";

/* The math functions, with the exponents of math:pow that allocate */
static const char *const xp3AllocMath =
    "(math:pi(), math:sqrt(4), math:pow(-1, 99999999999999999999), "
    "math:pow(4, 0.5), math:pow(2, 3), math:log(@a), math:exp10(()), "
    "math:atan2(0, -1))";

static const char *const xp3AllocMathExpected =
    "double:3.141592653589793 double:2 double:-1 double:2 double:8 "
    "double:0 double:3.141592653589793";

/* Making and calling each kind of function item */
static const char *const xp3AllocFunctionItems =
    "let $add := function($a, $b) { $a + $b }, $k := count($v), "
    "$c := function($n as xs:integer) as xs:integer { $n + $k }, "
    "$p := $add(?, 1), "
    "$g := function($h as function(xs:integer) as item()*) { $h(5) } "
    "return ($add(1, 2), $c(1), $p(2), $g($p), $g(abs#1), "
    "function-lookup(xs:QName('fn:concat'), 2)('a', 'b'), "
    "function-arity(substring#2), function-name(abs#1), "
    "xs:integer#1('7'), concat('x', ?)('y'), x[1] ! name#0, "
    "$v ! local-name#0 ! .(), 2 => $c(), upper-case#1 instance of "
    "function(xs:string?) as xs:string, "
    "(let $s := 'const' return function() { $s })(), "
    "('ab', 'c') ! string-length#0 ! .(), concat(?, ?, 'c')(?, 'b')('a'))";

static const char *const xp3AllocFunctionItemsExpected =
    "integer:3 integer:3 integer:3 integer:6 integer:5 string:ab integer:2 "
    "QName:fn:abs integer:7 string:xy function:fn:name#0 string:z string:x "
    "integer:4 boolean:true string:const integer:2 integer:1 string:abc";

/* The higher-order functions, the keys and buffers of fn:sort among
 * them */
static const char *const xp3AllocHigherOrder =
    "(for-each((1, 2), function($x) { $x * 2 }), "
    "filter(1 to 4, function($x) { $x mod 2 = 0 }), "
    "fold-left((1, 2, 3), 0, function($a, $b) { $a + $b }), "
    "fold-right(('a', 'b'), '', concat#2), "
    "for-each-pair((1, 2), (3, 4), function($a, $b) { $a * $b }), "
    "sort((5, 3, 1, 4, 2)), "
    "sort(x, (), function($e) { -number(substring($e/@id, 2)) }) ! "
    "string(@id), "
    "sort(('b', 'A', 'a'), " HTML_ASCII ", function($s) { ($s, 1) }))";

static const char *const xp3AllocHigherOrderExpected =
    "integer:2 integer:4 integer:2 integer:4 integer:6 string:ab "
    "integer:3 integer:8 integer:1 integer:2 integer:3 integer:4 "
    "integer:5 string:x2 string:x1 string:A string:a string:b";

/* Map constructors, lookups, calls, map tests and coercion; the merge
 * has enough keys to split nodes */
static const char *const xp3AllocMaps =
    "let $m := map { 'a': 1, 2: (x[1], 3), @a: map { 4: 5 } }, "
    "$n := map:merge(for $i in 1 to 40 return map { $i: $i * $i }), "
    "$f := function($g as function(xs:integer) as xs:integer?) "
    "{ $g(6) } "
    "return ($m?a, $m?2, $m(@a)?4, ($m, $n)?(2, 7), map:size($n), "
    "$m instance of map(xs:anyAtomicType, item()*), "
    "$n instance of map(xs:integer, xs:integer), "
    "$n instance of function(xs:integer) as xs:integer?, "
    "$f($n), $n(?)(3), for-each((1, 2), $n), "
    "deep-equal($n, map:merge(for $i in reverse(1 to 40) "
    "return map { $i: $i * $i })), map { 1: 2 }?*)";

static const char *const xp3AllocMapsExpected =
    "integer:1 e:x#x1 integer:3 integer:5 e:x#x1 integer:3 integer:4 "
    "integer:49 integer:40 boolean:true boolean:true boolean:true "
    "integer:36 integer:9 integer:1 integer:4 boolean:true integer:2";

/* The map functions, each duplicates mode of map:merge among them */
static const char *const xp3AllocMapFunctions =
    "let $m := map { 1: 'a', 2: 'b', 3: 'c' } "
    "return (map:keys(map:put($m, 1.0, 'z')) = 1.0, "
    "map:size(map:remove($m, (2, 5))), map:contains($m, 3), "
    "map:get($m, 3e0), map:entry('k', 'v')?k, "
    "sort(map:for-each($m, function($k, $v) { $v || $k })), "
    "map:merge(($m, map { 1: 'd' }), map { 'duplicates': 'use-last' })?1, "
    "map:merge(($m, map { 1: 'd' }, map { 1: 'e' }), "
    "map { 'duplicates': 'combine' })?1, "
    "map:merge(($m, map { 1: 'd' }), map { 'duplicates': 'use-any' })?1, "
    "map:size(map:merge(($m, map { 4: 'd' }), "
    "map { 'duplicates': 'reject' })))";

static const char *const xp3AllocMapFunctionsExpected =
    "boolean:true integer:2 boolean:true string:c string:v string:a1 "
    "string:b2 string:c3 string:d string:a string:d string:e string:a "
    "integer:4";

/* Array constructors, calls, lookups, array tests, coercion and
 * atomization; the curly constructor has enough members to grow */
static const char *const xp3AllocArrays =
    "let $a := [1, (x[1], 3), [4], ()], $b := array { 1 to 40 }, "
    "$f := function($g as function(xs:integer) as xs:integer) "
    "{ $g(6) } "
    "return ($a(2), $a?3?1, $a?*, $b?(2, 40), array:size($b), "
    "$a instance of array(item()*), $b instance of array(xs:integer), "
    "$b instance of function(xs:integer) as xs:integer, "
    "$f($b), $b(?)(3), for-each((1, 2), $b), data([1, [2, @a]]), "
    "[1, 2] = 2, deep-equal($b, array { for $i in 1 to 40 return $i }), "
    "[x[1]](1) is x[1], array:size([$a, $b, map { 1: $a }]))";

static const char *const xp3AllocArraysExpected =
    "e:x#x1 integer:3 integer:4 integer:1 e:x#x1 integer:3 [integer:4] "
    "integer:2 integer:40 integer:40 boolean:true boolean:true "
    "boolean:true integer:6 integer:3 integer:1 integer:2 integer:1 "
    "integer:2 untypedAtomic:1 boolean:true boolean:true boolean:true "
    "integer:3";

/* The array functions, fn:apply with more arguments than it keeps on
 * the stack, and map:find */
static const char *const xp3AllocArrayFunctions =
    "let $a := [1, 2, 3, 4] "
    "return (array:get($a, 2), array:put($a, 1, 'z'), "
    "array:append($a, 5)?5, array:subarray($a, 2, 2), "
    "array:remove($a, (1, 3)), array:insert-before($a, 2, 'i'), "
    "array:head($a), array:tail($a), array:reverse($a), "
    "array:join(($a, [5])), array:for-each($a, function($m) { $m * 2 }), "
    "array:filter($a, function($m) { $m mod 2 = 0 }), "
    "array:fold-left($a, 0, function($s, $m) { $s + $m }), "
    "array:fold-right($a, 0, function($m, $s) { $s - $m }), "
    "array:for-each-pair($a, $a, function($x, $y) { $x * $y }), "
    "array:sort(['b', 'A', 'a'], " HTML_ASCII ", "
    "function($s) { ($s, 1) }), "
    "array:flatten([$a, [[5]]]), apply(concat#3, ['a', 'b', 'c']), "
    "apply(function($a, $b, $c, $d, $e, $f, $g, $h, $i, $j) "
    "{ $a + $j }, array { 1 to 10 }), "
    "map:find(map { 1: [map { 1: 2 }] }, 1))";

static const char *const xp3AllocArrayFunctionsExpected =
    "integer:2 [string:z, integer:2, integer:3, integer:4] integer:5 "
    "[integer:2, integer:3] [integer:2, integer:4] "
    "[integer:1, string:i, integer:2, integer:3, integer:4] integer:1 "
    "[integer:2, integer:3, integer:4] "
    "[integer:4, integer:3, integer:2, integer:1] "
    "[integer:1, integer:2, integer:3, integer:4, integer:5] "
    "[integer:2, integer:4, integer:6, integer:8] [integer:2, integer:4] "
    "integer:10 integer:-10 [integer:1, integer:4, integer:9, integer:16] "
    "[string:A, string:a, string:b] integer:1 integer:2 integer:3 "
    "integer:4 integer:5 string:abc integer:11 [[map:1], integer:2]";

static xp3Sequence *
allocatingWork(xmlDocPtr doc, const char *text, char *code, size_t size) {
    xp3StaticContext *sctx = xp3NewStaticContext();
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3Sequence *bound = NULL;
    xp3Sequence *result = NULL;
    xp3Expr *expr = NULL;
    xp3Error *err = NULL;
    xmlNodePtr list[2];

    snprintf(code, size, "setup");
    list[0] = xmlDocGetRootElement(doc)->last;
    list[1] = xmlDocGetRootElement(doc)->children;
    if ((sctx == NULL) || (ctx == NULL) ||
        (xp3DeclareVariable(sctx, NULL, BAD_CAST "v") < 0) ||
        (xp3SetContextNode(ctx, xmlDocGetRootElement(doc)) < 0))
        goto done;
    bound = xp3NewNodeSequence(list, 2);
    if ((bound == NULL) || (xp3BindVariable(ctx, NULL, BAD_CAST "v",
                                            bound) < 0))
        goto done;
    expr = xp3Compile(sctx, BAD_CAST text, &err);
    if (expr != NULL)
        result = xp3Evaluate(expr, ctx, &err);
    snprintf(code, size, "%s", (err != NULL) ?
             (const char *) xp3ErrorCode(err) : "");

done:
    xp3ErrorFree(err);
    xp3FreeExpr(expr);
    xp3FreeSequence(bound);
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(sctx);
    return(result);
}

/* The result described, or "error:CODE" if there is none */
static void
describeOutcome(const xp3Sequence *result, const char *code, char *out,
                size_t size) {
    if (result == NULL)
        snprintf(out, size, "error:%s", code);
    else
        describe(result, out, size);
}

/*
 * Evaluate with each allocation failing in turn. The expected outcome
 * may be an error, "error:CODE", for an expression that raises one;
 * a failed allocation must still end in NO_MEMORY, never that error.
 */
static void
checkAllocationFailuresIn(const char *xml, const char *text,
                          const char *expected) {
    xmlDocPtr doc = parseDoc(xml);
    char actual[2048];
    char code[64];
    xp3Sequence *result;
    int i;

    if (doc == NULL)
        return;
    result = allocatingWork(doc, text, code, sizeof(code));
    describeOutcome(result, code, actual, sizeof(actual));
    check(strcmp(actual, expected) == 0, "reference evaluation");
    if (strcmp(actual, expected) != 0)
        fprintf(stderr, "  actual: %s (%s)\n", actual, code);
    xp3FreeSequence(result);

    if (!xp3TestAllocInstall()) {
        xp3TestSkip("this libxml2 ignores xmlMemSetup()");
        xp3TestAllocRestore();
        xmlFreeDoc(doc);
        return;
    }
    for (i = 0; i < 5000; i++) {
        int injected;

        xp3TestAllocFailAt(i);
        result = allocatingWork(doc, text, code, sizeof(code));
        injected = xp3TestAllocFailed();
        xp3TestAllocFailAt(-1);

        describeOutcome(result, code, actual, sizeof(actual));
        if (!injected) {
            check(strcmp(actual, expected) == 0,
                  "evaluation complete after allocation failures");
            xp3FreeSequence(result);
            break;
        }
        /* A failed allocation is never hidden: no result, NO_MEMORY */
        check(result == NULL, "a failed allocation fails the work");
        check((strcmp(code, "NO_MEMORY") == 0) ||
              (strcmp(code, "setup") == 0),
              "a failed allocation reports NO_MEMORY");
        xp3FreeSequence(result);
    }
    check(i > 0 && i < 5000, "allocation failure points exercised");
    xp3TestAllocRestore();
    xmlFreeDoc(doc);
}

static void
checkAllocationFailures(const char *text, const char *expected) {
    checkAllocationFailuresIn(xp3TestDoc, text, expected);
}

static void
testAllocationFailures(void) {
    checkAllocationFailures(xp3AllocExpr, xp3AllocExpected);
    checkAllocationFailures(xp3AllocOperators, xp3AllocOperatorsExpected);
    checkAllocationFailures(xp3AllocFunctions, xp3AllocFunctionsExpected);
    checkAllocationFailures(xp3AllocNumeric, xp3AllocNumericExpected);
    /* The exact value of a double or float, with the most digits */
    checkAllocationFailures("xs:decimal(4.9e-324) lt 1e-323, "
                            "xs:decimal(-1.7976931348623157e308) lt -1e308, "
                            "xs:decimal(xs:float('0.1')), "
                            "round(xs:decimal(35.425e0), 2)",
                            "boolean:true boolean:true "
                            "decimal:0.100000001490116119384765625 "
                            "decimal:35.42");
    checkAllocationFailures(xp3AllocMath, xp3AllocMathExpected);
    checkAllocationFailures(xp3AllocAggregate, xp3AllocAggregateExpected);
    checkAllocationFailures(xp3AllocStrings, xp3AllocStringsExpected);
    checkAllocationFailures(xp3AllocUnicode, xp3AllocUnicodeExpected);
    checkAllocationFailures(xp3AllocMatches, xp3AllocMatchesExpected);
    checkAllocationFailures(xp3AllocReplace, xp3AllocReplaceExpected);
    checkAllocationFailures(xp3AllocTokenize, xp3AllocTokenizeExpected);
    checkAllocationFailures("matches(x[1], '(')", "error:FORX0002");
    checkAllocationFailures("replace(x[1], 'o', '$')", "error:FORX0004");
    checkAllocationFailures("tokenize(x[1], 'o?')", "error:FORX0003");
    /* The error fn:error raises is allocated too; when that fails, the
     * evaluation fails with NO_MEMORY instead */
    checkAllocationFailures("error()", "error:FOER0000");
    checkAllocationFailures("error((), 'boom')", "error:FOER0000");
    /* Failing deep in the nesting is NO_MEMORY too, never XPDY0130 */
    checkAllocationFailures("upper-case(concat('a', lower-case(concat("
                            "string(-(-(-count($v)))), 'B'))))",
                            "string:A-2B");
    checkAllocationFailuresIn(xp3DeepDoc, xp3AllocCompare,
                              xp3AllocCompareExpected);
    checkAllocationFailuresIn(xp3NameDoc, xp3AllocNames,
                              xp3AllocNamesExpected);
    checkAllocationFailuresIn(xp3TreeDoc, xp3AllocTree, xp3AllocTreeExpected);
    checkAllocationFailuresIn(xp3PathDoc, xp3AllocPath, xp3AllocPathExpected);
    checkAllocationFailuresIn(xp3NamespaceDoc, xp3AllocNamespaces,
                              xp3AllocNamespacesExpected);
#if LIBXML_VERSION >= 21300
    checkAllocationFailuresIn(xp3UriDoc, xp3AllocBaseUri,
                              xp3AllocBaseUriExpected);
#endif
    checkAllocationFailuresIn(xp3UriDoc, xp3AllocIds, xp3AllocIdsExpected);
    checkAllocationFailures(xp3AllocFunctionItems,
                            xp3AllocFunctionItemsExpected);
    checkAllocationFailures("function($a as xs:integer) { $a }('x')",
                            "error:XPTY0004");
    checkAllocationFailures(xp3AllocHigherOrder,
                            xp3AllocHigherOrderExpected);
    checkAllocationFailures(xp3AllocMaps, xp3AllocMapsExpected);
    checkAllocationFailures(xp3AllocMapFunctions,
                            xp3AllocMapFunctionsExpected);
    /* A map built in part frees what it holds */
    checkAllocationFailures("map { 1: 2, 3: 4, 1.0: 5 }", "error:XQDY0137");
    checkAllocationFailures("map:merge((map { 1: 2 }, map { 1: 3 }), "
                            "map { 'duplicates': 'reject' })",
                            "error:FOJS0003");
    checkAllocationFailures("deep-equal(map { 1: 2 }, upper-case#1)",
                            "error:FOTY0015");
    /* A sort stopped by a comparison or a key frees what it built */
    checkAllocationFailures("sort((3, 1, 'a', 2))", "error:XPTY0004");
    checkAllocationFailures("sort((3, 1, 2), (), function($x) { "
                            "if ($x = 2) then error() else $x })",
                            "error:FOER0000");
    checkAllocationFailures(xp3AllocArrays, xp3AllocArraysExpected);
    checkAllocationFailures(xp3AllocArrayFunctions,
                            xp3AllocArrayFunctionsExpected);
    /* An array built in part, or a list of positions, frees what it
     * holds */
    checkAllocationFailures("array { 1, x[1], error() }", "error:FOER0000");
    checkAllocationFailures("array:for-each([1, 2, 'a'], "
                            "function($m) { $m + 1 })", "error:XPTY0004");
    checkAllocationFailures("array:remove([1, 2, 3], (1, 4))",
                            "error:FOAY0001");
    checkAllocationFailures("array:sort([3, 1, 'a', 2])", "error:XPTY0004");
    checkAllocationFailures("array:sort([3, 1, 2], (), function($x) { "
                            "if ($x = 2) then error() else $x })",
                            "error:FOER0000");
    checkAllocationFailures("apply(concat#2, [1])", "error:FOAP0001");
    checkAllocationFailures("deep-equal([1, [2]], [1, upper-case#1])",
                            "error:FOTY0015");
}

/*
 * Call a function item through the API with each allocation failing in
 * turn. The item and the arguments are made before, so the failures
 * are those of the call: converting the arguments, binding them, the
 * body and the result.
 */
static void
checkCallAllocationFailures(const xp3Sequence *seq, size_t index,
                            xp3Sequence **args, size_t count,
                            const char *expected) {
    xp3Sequence *result;
    xp3Error *err = NULL;
    char actual[256];
    int i;

    for (i = 0; i < 1000; i++) {
        int injected;

        xp3TestAllocFailAt(i);
        result = xp3CallFunction(seq, index, NULL, args, count, &err);
        injected = xp3TestAllocFailed();
        xp3TestAllocFailAt(-1);

        if (!injected) {
            describe(result, actual, sizeof(actual));
            check((result != NULL) && (strcmp(actual, expected) == 0),
                  "call complete after allocation failures");
            xp3FreeSequence(result);
            xp3ErrorFree(err);
            break;
        }
        check((result == NULL) && (err != NULL) &&
              (strcmp((const char *) xp3ErrorCode(err), "NO_MEMORY") == 0),
              "a failed allocation fails the call with NO_MEMORY");
        xp3FreeSequence(result);
        xp3ErrorFree(err);
        err = NULL;
    }
    check(i > 0 && i < 1000, "call allocation failure points exercised");
}

static void
testCallFunctionAllocationFailures(void) {
    const int64_t two = 2;
    xmlDocPtr doc = parseDoc(xp3TestDoc);
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3Sequence *seq = NULL;
    xp3Sequence *args[2];
    const xmlChar *str = BAD_CAST "7";

    args[0] = xp3NewIntegerSequence(&two, 1);
    args[1] = xp3NewStringSequence(&str, 1);
    if ((doc == NULL) || (ctx == NULL) || (args[0] == NULL) ||
        (args[1] == NULL) ||
        (xp3SetContextNode(ctx, xmlDocGetRootElement(doc)) < 0)) {
        check(0, "call allocation test set up");
        goto done;
    }
    seq = evaluate(ctx, "let $k := x return (function($a as xs:double, "
                   "$b) as xs:string { string($a + count($k)) || $b }, "
                   "concat(?, '!'), name#0, xs:integer#1, "
                   "function($f as function(xs:string) as item()) "
                   "{ $f }(upper-case#1), function() { 'constant' }, "
                   "map { '7': 'seven' }, [10, 20])");
    if (xp3SequenceLength(seq) != 8) {
        check(0, "items for the allocation-failure test");
        goto done;
    }
    if (!xp3TestAllocInstall()) {
        xp3TestSkip("this libxml2 ignores xmlMemSetup()");
        xp3TestAllocRestore();
        goto done;
    }
    checkCallAllocationFailures(seq, 0, args, 2, "string:47");
    checkCallAllocationFailures(seq, 1, args + 1, 1, "string:7!");
    checkCallAllocationFailures(seq, 2, NULL, 0, "string:r");
    checkCallAllocationFailures(seq, 3, args + 1, 1, "integer:7");
    checkCallAllocationFailures(seq, 4, args + 1, 1, "string:7");
    /* The constant of the item's expression is copied */
    checkCallAllocationFailures(seq, 5, NULL, 0, "string:constant");
    checkCallAllocationFailures(seq, 6, args + 1, 1, "string:seven");
    checkCallAllocationFailures(seq, 7, args, 1, "integer:20");
    xp3TestAllocRestore();

done:
    xp3FreeSequence(args[0]);
    xp3FreeSequence(args[1]);
    xp3FreeSequence(seq);
    xp3FreeDynamicContext(ctx);
    xmlFreeDoc(doc);
}

/*
 * Extension functions
 */

#define EXT_NS "urn:example"

/* A string result; NULL if it can't be made, as on allocation failure */
static xp3Sequence *
extString(const char *str) {
    const xmlChar *strs[1];

    strs[0] = BAD_CAST str;
    return(xp3NewStringSequence(strs, 1));
}

/*
 * The arguments as the implementation gets them, "type:value" for each
 * item and " |" between arguments, as one xs:string
 */
static xp3Sequence *
extArgs(xp3FunctionCall *call, xp3Sequence **args, int count,
        void *userData) {
    char out[512];
    size_t used = 0;
    int i;

    (void) call;
    (void) userData;
    out[0] = 0;
    for (i = 0; i < count; i++) {
        size_t j;

        if (i > 0)
            used = appendText(out, sizeof(out), used, "|");
        for (j = 0; j < xp3SequenceLength(args[i]); j++) {
            int type = xp3SequenceAtomicType(args[i], j);
            xmlChar *value = xp3SequenceStringValue(args[i], j);
            char item[128];

            if (value == NULL)
                return(NULL);
            snprintf(item, sizeof(item), "%s:%s",
                     (type >= 0) ?
                     (const char *) xp3AtomicTypeName((xp3AtomicType) type) :
                     "node", (const char *) value);
            xmlFree(value);
            used = appendText(out, sizeof(out), used, item);
        }
    }
    return(extString(out));
}

/* A result chosen by the argument, for checking declared result types;
 * the user data is a node to return */
static xp3Sequence *
extResult(xp3FunctionCall *call, xp3Sequence **args, int count,
          void *userData) {
    xmlChar *kind = xp3SequenceStringValue(args[0], 0);
    xp3Sequence *result = NULL;
    xmlNodePtr node = userData;
    int64_t integers[2] = { 1, 2 };
    double dbl = 1.5;

    (void) call;
    (void) count;
    if (kind == NULL)
        return(NULL);
    if (xmlStrEqual(kind, BAD_CAST "integer"))
        result = xp3NewIntegerSequence(integers, 1);
    else if (xmlStrEqual(kind, BAD_CAST "integers"))
        result = xp3NewIntegerSequence(integers, 2);
    else if (xmlStrEqual(kind, BAD_CAST "double"))
        result = xp3NewDoubleSequence(&dbl, 1);
    else if (xmlStrEqual(kind, BAD_CAST "string"))
        result = extString("a");
    else if (xmlStrEqual(kind, BAD_CAST "empty"))
        result = xp3NewIntegerSequence(NULL, 0);
    else if (xmlStrEqual(kind, BAD_CAST "node"))
        result = xp3NewNodeSequence(&node, 1);
    xmlFree(kind);
    return(result);
}

/* Errors raised the ways an implementation can */
static xp3Sequence *
extFail(xp3FunctionCall *call, xp3Sequence **args, int count,
        void *userData) {
    xmlChar *how = xp3SequenceStringValue(args[0], 0);
    xp3Sequence *result = NULL;

    (void) count;
    (void) userData;
    if (how == NULL)
        return(NULL);
    if (xmlStrEqual(how, BAD_CAST "standard")) {
        xp3FunctionError(call, NULL, BAD_CAST "FORG0001", BAD_CAST "bad");
    } else if (xmlStrEqual(how, BAD_CAST "user")) {
        xp3FunctionError(call, BAD_CAST "urn:errors", BAD_CAST "oops",
                         NULL);
    } else if (xmlStrEqual(how, BAD_CAST "default")) {
        xp3FunctionError(call, NULL, NULL, BAD_CAST "default code");
    } else if (xmlStrEqual(how, BAD_CAST "twice")) {
        xp3FunctionError(call, NULL, BAD_CAST "FOAR0001", BAD_CAST "first");
        xp3FunctionError(call, NULL, BAD_CAST "FOAR0002", BAD_CAST "second");
    } else if (xmlStrEqual(how, BAD_CAST "and-value")) {
        xp3FunctionError(call, NULL, BAD_CAST "FORG0001", NULL);
        result = extString("ignored");
    }
    /* "null": NULL without an error */
    xmlFree(how);
    return(result);
}

/* The user data of the registration and of the evaluation, as
 * "registration:evaluation" */
static xp3Sequence *
extUserData(xp3FunctionCall *call, xp3Sequence **args, int count,
            void *userData) {
    const char *data = xp3FunctionUserData(call);
    char out[128];

    (void) args;
    (void) count;
    snprintf(out, sizeof(out), "%s:%s", (const char *) userData,
             (data != NULL) ? data : "none");
    return(extString(out));
}

/* The registration's user data, a string */
static xp3Sequence *
extLabel(xp3FunctionCall *call, xp3Sequence **args, int count,
         void *userData) {
    (void) call;
    (void) args;
    (void) count;
    return(extString(userData));
}

/* Twice the argument, counting the calls in the user data */
static xp3Sequence *
extTwice(xp3FunctionCall *call, xp3Sequence **args, int count,
         void *userData) {
    int64_t value;

    (void) call;
    (void) count;
    (*(int *) userData)++;
    if (xp3SequenceInteger(args[0], 0, &value) != 0)
        return(NULL);
    value *= 2;
    return(xp3NewIntegerSequence(&value, 1));
}

/* Five integers */
static xp3Sequence *
extFive(xp3FunctionCall *call, xp3Sequence **args, int count,
        void *userData) {
    static const int64_t values[] = { 1, 2, 3, 4, 5 };

    (void) call;
    (void) args;
    (void) count;
    (void) userData;
    return(xp3NewIntegerSequence(values, 5));
}

/* A value of the type the user data names, from the argument's
 * string, raising the error of an invalid one as a binding would */
static xp3Sequence *
extAtomic(xp3FunctionCall *call, xp3Sequence **args, int count,
          void *userData) {
    xmlChar *lexical = xp3SequenceStringValue(args[0], 0);
    const xmlChar *lexicals[1];
    xp3Sequence *result;
    xp3Error *err = NULL;

    (void) count;
    if (lexical == NULL)
        return(NULL);
    lexicals[0] = lexical;
    result = xp3NewAtomicSequence(
        (xp3AtomicType) xp3TypeLookup(BAD_CAST userData), lexicals, 1, &err);
    if ((result == NULL) &&
        !xmlStrEqual(xp3ErrorCode(err), BAD_CAST "NO_MEMORY"))
        xp3FunctionError(call, xp3ErrorNamespace(err), xp3ErrorCode(err),
                         xp3ErrorMessage(err));
    xp3ErrorFree(err);
    xmlFree(lexical);
    return(result);
}

/* The argument itself */
static xp3Sequence *
extSame(xp3FunctionCall *call, xp3Sequence **args, int count,
        void *userData) {
    (void) call;
    (void) count;
    (void) userData;
    return(xp3SequenceRef(args[0]));
}

/* The argument kept after the call, as a binding may keep one */
static xp3Sequence *extKept;

static xp3Sequence *
extKeep(xp3FunctionCall *call, xp3Sequence **args, int count,
        void *userData) {
    (void) call;
    (void) count;
    (void) userData;
    xp3FreeSequence(extKept);
    extKept = xp3SequenceRef(args[0]);
    if (extKept == NULL)
        return(NULL);
    return(xp3NewIntegerSequence(NULL, 0));
}

/* The integers 1 to the argument, made in C */
static xp3Sequence *
extRange(xp3FunctionCall *call, xp3Sequence **args, int count,
         void *userData) {
    xp3Sequence *result;
    int64_t *values;
    int64_t n;
    int64_t i;

    (void) call;
    (void) count;
    (void) userData;
    if ((xp3SequenceInteger(args[0], 0, &n) != 0) || (n < 0) ||
        (n > 100000))
        return(NULL);
    values = xmlMalloc(((size_t) n + 1) * sizeof(*values));
    if (values == NULL)
        return(NULL);
    for (i = 0; i < n; i++)
        values[i] = i + 1;
    result = xp3NewIntegerSequence(values, (size_t) n);
    xmlFree(values);
    return(result);
}

/* $f($x) */
static xp3Sequence *
extCallItem(xp3FunctionCall *call, xp3Sequence **args, int count,
            void *userData) {
    (void) count;
    (void) userData;
    return(xp3FunctionCallItem(call, args[0], 0, &args[1], 1));
}

/* $f($f, $n), so that $f can call this again */
static xp3Sequence *
extRecurse(xp3FunctionCall *call, xp3Sequence **args, int count,
           void *userData) {
    (void) count;
    (void) userData;
    return(xp3FunctionCallItem(call, args[0], 0, args, 2));
}

/* $f(1), $f(2) ... $f($n), and the value of the last call; an error
 * of any call is the error of the extension */
static xp3Sequence *
extRepeat(xp3FunctionCall *call, xp3Sequence **args, int count,
          void *userData) {
    xp3Sequence *result = NULL;
    int64_t n;
    int64_t i;

    (void) count;
    (void) userData;
    if (xp3SequenceInteger(args[1], 0, &n) != 0)
        return(NULL);
    for (i = 1; i <= n; i++) {
        xp3Sequence *arg = xp3NewIntegerSequence(&i, 1);

        xp3FreeSequence(result);
        result = NULL;
        if (arg == NULL)
            return(NULL);
        result = xp3FunctionCallItem(call, args[0], 0, &arg, 1);
        xp3FreeSequence(arg);
        if (result == NULL)
            return(NULL);
    }
    return(result);
}

/* The value of $f(), kept after the call as a binding may keep one */
static xp3Sequence *
extKeepCall(xp3FunctionCall *call, xp3Sequence **args, int count,
            void *userData) {
    xp3Sequence *result;

    (void) count;
    (void) userData;
    result = xp3FunctionCallItem(call, args[0], 0, NULL, 0);
    if (result == NULL)
        return(NULL);
    xp3FreeSequence(extKept);
    extKept = xp3SequenceRef(result);
    xp3FreeSequence(result);
    if (extKept == NULL)
        return(NULL);
    return(xp3NewIntegerSequence(NULL, 0));
}

/* Whether the signature names one of the local names, a NULL-terminated
 * list; NULL is all of them */
static int
extSelected(const char *signature, const char *const *names) {
    size_t len;

    if (names == NULL)
        return(1);
    for (; *names != NULL; names++) {
        len = strlen(*names);
        if ((strncmp(signature + 3, *names, len) == 0) &&
            (signature[3 + len] == '('))
            return(1);
    }
    return(0);
}

/* The functions most tests use, with the prefix ex: all of them, or
 * only the ones in names */
static xp3StaticContext *
extContext(xmlNodePtr node, int *counter, const char *const *names) {
    static const struct {
        const char *signature;
        int flags;
        xp3FunctionImpl impl;
        int data;               /* 0 none, 1 node, 2 counter, 3 label */
        const char *label;
    } functions[] = {
        { "ex:args($a as xs:double?, $b as xs:string*, $c as xs:integer) "
          "as xs:string", 0, extArgs, 0, NULL },
        { "ex:empty-arg($a as empty-sequence()) as xs:string", 0, extArgs,
          0, NULL },
        { "ex:integer($kind as xs:string) as xs:integer", 0, extResult, 1,
          NULL },
        { "ex:double($kind as xs:string) as xs:double", 0, extResult, 1,
          NULL },
        { "ex:string($kind as xs:string) as xs:string", 0, extResult, 1,
          NULL },
        { "ex:node($kind as xs:string) as node()", 0, extResult, 1, NULL },
        { "ex:nothing($kind as xs:string) as empty-sequence()", 0,
          extResult, 1, NULL },
        { "ex:any($kind as xs:string)", 0, extResult, 1, NULL },
        { "ex:fail($how as xs:string)", 0, extFail, 0, NULL },
        { "ex:user-data() as xs:string", 0, extUserData, 3, "registered" },
        { "ex:f() as xs:string", 0, extLabel, 3, "zero" },
        { "ex:f($a) as xs:string", 0, extLabel, 3, "one" },
        { "ex:det($a as xs:integer) as xs:integer",
          XP3_FUNCTION_DETERMINISTIC, extTwice, 2, NULL },
        { "ex:nondet($a as xs:integer) as xs:integer", 0, extTwice, 2,
          NULL },
        { "ex:five() as xs:integer+", 0, extFive, 0, NULL },
        { "ex:decimal($s as xs:string) as xs:decimal", 0, extAtomic, 3,
          "decimal" },
        { "ex:untyped($s as xs:string)", 0, extAtomic, 3, "untypedAtomic" },
        { "ex:untyped-integer($s as xs:string) as xs:integer", 0, extAtomic,
          3, "untypedAtomic" },
        { "ex:same($a)", 0, extSame, 0, NULL },
        { "ex:keep($a) as empty-sequence()", 0, extKeep, 0, NULL },
        { "ex:range($n as xs:integer)", 0, extRange, 0, NULL },
        { "ex:range-integers($n as xs:integer) as xs:integer*", 0, extRange,
          0, NULL },
        { "ex:call-item($f, $x)", 0, extCallItem, 0, NULL },
        { "ex:recurse($f, $n)", 0, extRecurse, 0, NULL },
        { "ex:repeat($f, $n as xs:integer)", 0, extRepeat, 0, NULL },
        { "ex:keep-call($f) as empty-sequence()", 0, extKeepCall, 0, NULL }
    };
    xp3StaticContext *ctx = xp3NewStaticContext();
    size_t i;

    if ((ctx == NULL) ||
        (xp3DeclareNamespace(ctx, BAD_CAST "ex", BAD_CAST EXT_NS) < 0)) {
        xp3FreeStaticContext(ctx);
        return(NULL);
    }
    for (i = 0; i < sizeof(functions) / sizeof(functions[0]); i++) {
        void *data = (functions[i].data == 1) ? (void *) node :
                     (functions[i].data == 2) ? (void *) counter :
                     (functions[i].data == 3) ? (void *) functions[i].label :
                     NULL;

        if (!extSelected(functions[i].signature, names))
            continue;
        if (xp3RegisterFunction(ctx, BAD_CAST functions[i].signature,
                                functions[i].flags, functions[i].impl, data,
                                NULL) < 0) {
            xp3FreeStaticContext(ctx);
            return(NULL);
        }
    }
    return(ctx);
}

static const struct {
    const char *expr;
    const char *expected;
} extensionCases[] = {
    /* Arguments are converted: atomized, untyped values cast, numbers
     * promoted, xs:anyURI to xs:string */
    { "ex:args(1, 'a', 3)", "string:double:1 | string:a | integer:3" },
    { "ex:args(2.5, ('a', 'b'), 3)",
      "string:double:2.5 | string:a string:b | integer:3" },
    { "ex:args(@a, xs:anyURI('urn:u'), x[1]/@id = 'x1')",
      "error:XPTY0004" },
    { "ex:args(@a, xs:anyURI('urn:u'), 3)",
      "string:double:1 | string:urn:u | integer:3" },
    { "ex:args(xs:untypedAtomic('4'), x[1], xs:untypedAtomic('5'))",
      "string:double:4 | string:one | integer:5" },
    { "ex:args((), (), xs:byte(7))", "string:| | byte:7" },
    { "ex:args(xs:untypedAtomic('x'), (), 3)", "error:FORG0001" },
    { "ex:args('1', (), 3)", "error:XPTY0004" },
    { "ex:args((1, 2), (), 3)", "error:XPTY0004" },
    { "ex:args((), (), ())", "error:XPTY0004" },
    { "ex:args((), (), (1, 2))", "error:XPTY0004" },
    { "ex:args((), (), 1.5)", "error:XPTY0004" },
    { "ex:empty-arg(())", "string:" },
    { "ex:empty-arg(1)", "error:XPTY0004" },

    /* The result is converted and checked the same way */
    { "ex:integer('integer')", "integer:1" },
    { "ex:integer('integers')", "error:XPTY0004" },
    { "ex:integer('empty')", "error:XPTY0004" },
    { "ex:integer('string')", "error:XPTY0004" },
    { "ex:integer('double')", "error:XPTY0004" },
    { "ex:double('integer')", "double:1" },
    { "ex:string('node')", "string:one" },
    { "ex:node('node')", "e:x#x1" },
    { "ex:node('string')", "error:XPTY0004" },
    { "ex:nothing('empty')", "" },
    { "ex:nothing('integer')", "error:XPTY0004" },
    { "ex:any('integers'), ex:any('node')",
      "integer:1 integer:2 e:x#x1" },

    /* Errors from the implementation; NULL without one is a failed
     * allocation */
    { "ex:fail('standard')", "error:FORG0001" },
    { "ex:fail('user')", "error:oops" },
    { "ex:fail('default')", "error:FOER0000" },
    { "ex:fail('twice')", "error:FOAR0001" },
    { "ex:fail('and-value')", "error:FORG0001" },
    { "ex:fail('null')", "error:NO_MEMORY" },

    /* Arities, arrows, and references as for built-in functions */
    { "ex:f(), ex:f(1), 2 => ex:f()", "string:zero string:one string:one" },
    { "ex:f(1, 2)", "error:XPST0017" },
    { "ex:f#1", "function:ex:f#1" },
    { "ex:f#1(1), ex:f(?)(2), function-name(ex:f#0)",
      "string:one string:one QName:ex:f" },
    { "ex:f(?)", "function:#1" },
    { "function-lookup(xs:QName('ex:f'), 0)(), "
      "function-lookup(xs:QName('ex:f'), 2)", "string:zero" },
    { "ex:nondet(2) + ex:det(3)", "integer:10" },

    /* Results of any atomic type, from their lexical forms */
    { "ex:decimal(' 2.50 ')", "decimal:2.5" },
    { "ex:decimal('x')", "error:FORG0001" },
    { "ex:untyped('7') + 1", "double:8" },
    { "ex:untyped-integer('7')", "integer:7" },
    { "ex:untyped-integer('x')", "error:FORG0001" },

    /* An argument returned: a constant, a range, nodes, nothing */
    { "ex:same((1, 'a'))", "integer:1 string:a" },
    { "ex:same(1 to 3)", "integer:1 integer:2 integer:3" },
    { "ex:same(x[1])", "e:x#x1" },
    { "ex:same(())", "" }
};

static void
testExtensionFunctions(void) {
    xmlDocPtr doc = parseDoc(xp3TestDoc);
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3StaticContext *sctx;
    int counter = 0;
    size_t i;

    if ((doc == NULL) || (ctx == NULL) ||
        (xp3SetContextNode(ctx, xmlDocGetRootElement(doc)) < 0)) {
        check(0, "extension function test set up");
        goto done;
    }
    sctx = extContext(xmlDocGetRootElement(doc)->children, &counter, NULL);
    if (sctx == NULL) {
        check(0, "extension functions registered");
        goto done;
    }
    for (i = 0; i < sizeof(extensionCases) / sizeof(extensionCases[0]); i++)
        checkEval(sctx, ctx, extensionCases[i].expr,
                  extensionCases[i].expected);

    /* Extension functions exist at every level */
    xp3SetStaticContextLanguageLevel(sctx, XP3_XPATH_20);
    checkEval(sctx, ctx, "ex:f(1), ex:det(1)", "string:one integer:2");
    xp3FreeStaticContext(sctx);

done:
    xp3FreeDynamicContext(ctx);
    xmlFreeDoc(doc);
}

/* An error from an implementation, with its code, namespace, message
 * and position */
static void
checkExtensionError(const xp3StaticContext *sctx, const char *expr,
                    const char *code, const char *ns, const char *message,
                    int column) {
    xp3Expr *compiled = xp3Compile(sctx, BAD_CAST expr, NULL);
    xp3Error *err = NULL;

    check((compiled != NULL) && (xp3Evaluate(compiled, NULL, &err) == NULL) &&
          xmlStrEqual(xp3ErrorCode(err), BAD_CAST code) &&
          xmlStrEqual(xp3ErrorNamespace(err), BAD_CAST ns) &&
          (((message == NULL) && (xp3ErrorMessage(err) == NULL)) ||
           xmlStrEqual(xp3ErrorMessage(err), BAD_CAST message)) &&
          (xp3ErrorLine(err) == 1) && (xp3ErrorColumn(err) == column), expr);
    xp3ErrorFree(err);
    xp3FreeExpr(compiled);
}

static void
testExtensionErrors(void) {
    xp3StaticContext *sctx = extContext(NULL, NULL, NULL);

    if (sctx == NULL) {
        check(0, "extension functions registered");
        return;
    }
    checkExtensionError(sctx, "1 + ex:fail('standard')", "FORG0001",
                        XP3_ERR_NS, "bad", 5);
    checkExtensionError(sctx, "ex:fail('user')", "oops", "urn:errors", NULL,
                        1);
    checkExtensionError(sctx, "ex:fail('default')", "FOER0000", XP3_ERR_NS,
                        "default code", 1);
    checkExtensionError(sctx, "(1, ex:fail('twice'))", "FOAR0001",
                        XP3_ERR_NS, "first", 5);
    checkExtensionError(sctx, "ex:integer('string')", "XPTY0004",
                        XP3_ERR_NS, "the result of ex:integer#1 is an "
                        "xs:string, where xs:integer is expected", 1);
    xp3FreeStaticContext(sctx);
}

static void
testExtensionUserData(void) {
    xp3StaticContext *sctx = extContext(NULL, NULL, NULL);
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    char handler[] = "handler";

    if ((sctx == NULL) || (ctx == NULL)) {
        check(0, "user data test set up");
        goto done;
    }
    checkEval(sctx, NULL, "ex:user-data()", "string:registered:none");
    checkEval(sctx, ctx, "ex:user-data()", "string:registered:none");
    check(xp3SetDynamicContextUserData(ctx, handler) == 0,
          "user data set on a dynamic context");
    checkEval(sctx, ctx, "ex:user-data()", "string:registered:handler");
    check(xp3SetDynamicContextUserData(NULL, handler) < 0,
          "user data on a NULL context");
    check(xp3FunctionUserData(NULL) == NULL, "user data of a NULL call");
    xp3FunctionError(NULL, NULL, NULL, NULL);

done:
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(sctx);
}

/*
 * A deterministic function with constant arguments is called once,
 * while compiling; a nondeterministic one on every evaluation
 */
static void
testExtensionFolding(void) {
    xp3StaticContext *sctx;
    xp3Expr *det;
    xp3Expr *nondet;
    xp3Expr *variable;
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3Sequence *value;
    char actual[64];
    int counter = 0;
    int64_t two = 2;
    int i;

    sctx = extContext(NULL, &counter, NULL);
    value = xp3NewIntegerSequence(&two, 1);
    if ((sctx == NULL) || (ctx == NULL) || (value == NULL) ||
        (xp3DeclareVariable(sctx, NULL, BAD_CAST "v") < 0) ||
        (xp3BindVariable(ctx, NULL, BAD_CAST "v", value) < 0)) {
        check(0, "folding test set up");
        xp3FreeStaticContext(sctx);
        xp3FreeDynamicContext(ctx);
        xp3FreeSequence(value);
        return;
    }
    det = xp3Compile(sctx, BAD_CAST "ex:det(2)", NULL);
    check(counter == 1, "a deterministic call is evaluated when compiling");
    nondet = xp3Compile(sctx, BAD_CAST "ex:nondet(2)", NULL);
    variable = xp3Compile(sctx, BAD_CAST "ex:det($v)", NULL);
    check(counter == 1, "a nondeterministic call is not");
    xp3FreeStaticContext(sctx);

    for (i = 0; i < 3; i++) {
        xp3Sequence *results[3];
        int j;

        results[0] = xp3Evaluate(det, ctx, NULL);
        results[1] = xp3Evaluate(nondet, ctx, NULL);
        results[2] = xp3Evaluate(variable, ctx, NULL);
        for (j = 0; j < 3; j++) {
            describe(results[j], actual, sizeof(actual));
            check(strcmp(actual, "integer:4") == 0,
                  "extension calls evaluate to their value");
            xp3FreeSequence(results[j]);
        }
    }
    check(counter == 7, "the unfolded calls are evaluated each time");

    xp3FreeExpr(det);
    xp3FreeExpr(nondet);
    xp3FreeExpr(variable);
    xp3FreeSequence(value);
    xp3FreeDynamicContext(ctx);
}

/* The static context may be freed before evaluating: the expression
 * owns copies of the functions it calls */
static void
testExtensionAfterFree(void) {
    int counter = 0;
    xp3StaticContext *sctx = extContext(NULL, &counter, NULL);
    xp3Expr *expr;
    xp3Sequence *result;
    char actual[128];

    if (sctx == NULL) {
        check(0, "extension functions registered");
        return;
    }
    expr = xp3Compile(sctx, BAD_CAST "ex:f(), ex:args(1, 'a', 3), "
                      "ex:nondet(4)", NULL);
    xp3FreeStaticContext(sctx);
    result = xp3Evaluate(expr, NULL, NULL);
    describe(result, actual, sizeof(actual));
    check(strcmp(actual, "string:zero string:double:1 | string:a | "
                 "integer:3 integer:8") == 0,
          "an expression calls its extension functions after the static "
          "context is freed");
    xp3FreeSequence(result);
    xp3FreeExpr(expr);
}

/* The result of an implementation counts against the sequence limit */
static void
testExtensionLimits(void) {
    xp3StaticContext *sctx = extContext(NULL, NULL, NULL);
    xp3DynamicContext *ctx = xp3NewDynamicContext();

    if ((sctx == NULL) || (ctx == NULL)) {
        check(0, "limit test set up");
        goto done;
    }
    checkEval(sctx, ctx, "count(ex:five())", "integer:5");

    /* Steps count the conversion of the result, an item at a time, not
     * the C code that made it */
    xp3SetMaxSteps(ctx, 1000);
    checkEval(sctx, ctx, "count(ex:range(5000))", "integer:5000");
    checkEval(sctx, ctx, "count(ex:range-integers(500))", "integer:500");
    checkEval(sctx, ctx, "count(ex:range-integers(5000))", "error:XPDY0130");
    xp3SetMaxSteps(ctx, 0);

    xp3SetMaxSequenceLength(ctx, 4);
    checkEval(sctx, ctx, "count(ex:five())", "error:XPDY0130");

done:
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(sctx);
}

/*
 * An argument kept with xp3SequenceRef() outlives the expression: a
 * folded constant is copied, any other sequence gets a reference
 */
static void
testExtensionKeep(void) {
    xp3StaticContext *sctx = extContext(NULL, NULL, NULL);
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3Sequence *bound = NULL;
    xp3Sequence *result;
    xp3Expr *expr = NULL;
    int64_t values[2] = { 5, 6 };
    char actual[128];

    if ((sctx == NULL) || (ctx == NULL) ||
        (xp3DeclareVariable(sctx, NULL, BAD_CAST "v") < 0)) {
        check(0, "keep test set up");
        goto done;
    }

    expr = xp3Compile(sctx, BAD_CAST "ex:keep((1, 'a', 2.5))", NULL);
    if ((expr == NULL) || (expr->constantCount != 1)) {
        check(0, "the argument is a folded constant");
        goto done;
    }
    result = xp3Evaluate(expr, NULL, NULL);
    check((result != NULL) && (xp3SequenceLength(result) == 0),
          "ex:keep evaluated");
    xp3FreeSequence(result);
    check((extKept != NULL) && (extKept != expr->constants[0]) &&
          (extKept->refs == 1),
          "a constant argument is kept as a copy");
    check(expr->constants[0]->refs == XP3_REFS_CONSTANT,
          "the constant is unchanged");
    xp3FreeExpr(expr);
    expr = NULL;
    describe(extKept, actual, sizeof(actual));
    check(strcmp(actual, "integer:1 string:a decimal:2.5") == 0,
          "a kept constant argument outlives its expression");
    xp3FreeSequence(extKept);
    extKept = NULL;

    bound = xp3NewIntegerSequence(values, 2);
    expr = xp3Compile(sctx, BAD_CAST "ex:keep($v)", NULL);
    if ((bound == NULL) || (expr == NULL) ||
        (xp3BindVariable(ctx, NULL, BAD_CAST "v", bound) < 0)) {
        check(0, "keep test with a variable set up");
        goto done;
    }
    result = xp3Evaluate(expr, ctx, NULL);
    xp3FreeSequence(result);
    check(extKept == bound, "any other argument is kept itself");
    xp3FreeExpr(expr);
    expr = NULL;
    xp3FreeDynamicContext(ctx);
    ctx = NULL;
    xp3FreeSequence(bound);
    bound = NULL;
    describe(extKept, actual, sizeof(actual));
    check(strcmp(actual, "integer:5 integer:6") == 0,
          "a kept argument outlives the evaluation");
    xp3FreeSequence(extKept);
    extKept = NULL;
    check(xp3SequenceRef(NULL) == NULL, "keeping NULL");

done:
    xp3FreeExpr(expr);
    xp3FreeSequence(bound);
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(sctx);
}

/* Call the first argument, a function item of arity 1, with the
 * second */
static xp3Sequence *
extCall(xp3FunctionCall *call, xp3Sequence **args, int count,
        void *userData) {
    (void) call;
    (void) count;
    (void) userData;
    return(xp3CallFunction(args[0], 0, NULL, &args[1], 1, NULL));
}

/*
 * An extension function may pass its arguments to xp3CallFunction(),
 * constants of its expression among them. They are copied for the
 * call, so an item that the call makes and that keeps one outlives
 * the expression.
 */
static void
testExtensionCallsItem(void) {
    xp3StaticContext *sctx = xp3NewStaticContext();
    xp3Sequence *f = NULL;
    xp3Sequence *g = NULL;

    if ((sctx == NULL) ||
        (xp3DeclareNamespace(sctx, BAD_CAST "ex", BAD_CAST EXT_NS) < 0) ||
        (xp3RegisterFunction(sctx, BAD_CAST "ex:call($f, $s)", 0, extCall,
                             NULL, NULL) < 0) ||
        (xp3DeclareVariable(sctx, NULL, BAD_CAST "f") < 0)) {
        check(0, "extension call test set up");
        goto done;
    }
    f = evaluate(NULL, "function($s) { function() { $s } }");
    g = evaluateWithF(sctx, f, "ex:call($f, 'constant of the caller')");
    xp3FreeSequence(f);
    f = NULL;
    checkCall(g, 0, NULL, NULL, 0, "string:constant of the caller");

done:
    xp3FreeSequence(g);
    xp3FreeSequence(f);
    xp3FreeStaticContext(sctx);
}

/* The expression that extBind() evaluates, function() { $v } */
static xp3Expr *extBindExpr;

/* Bind the argument to $v of another expression and return the
 * closure that expression makes over it */
static xp3Sequence *
extBind(xp3FunctionCall *call, xp3Sequence **args, int count,
        void *userData) {
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3Sequence *result = NULL;

    (void) call;
    (void) count;
    (void) userData;
    if ((ctx != NULL) &&
        (xp3BindVariable(ctx, NULL, BAD_CAST "v", args[0]) == 0))
        result = xp3Evaluate(extBindExpr, ctx, NULL);
    xp3FreeDynamicContext(ctx);
    return(result);
}

/*
 * An extension function may bind its argument, a constant of its
 * expression, to a variable of another expression, whose closure over
 * it keeps only that other expression. xp3BindVariable() copies the
 * constant, so the closure outlives the calling expression.
 */
static void
testExtensionBindsArgument(void) {
    xp3StaticContext *inner = xp3NewStaticContext();
    xp3StaticContext *sctx = xp3NewStaticContext();
    xp3Expr *expr = NULL;
    xp3Sequence *g = NULL;

    if ((inner == NULL) || (sctx == NULL) ||
        (xp3DeclareVariable(inner, NULL, BAD_CAST "v") < 0) ||
        ((extBindExpr = xp3Compile(inner, BAD_CAST "function() { $v }",
                                   NULL)) == NULL) ||
        (xp3DeclareNamespace(sctx, BAD_CAST "ex", BAD_CAST EXT_NS) < 0) ||
        (xp3RegisterFunction(sctx, BAD_CAST "ex:bind($x)", 0, extBind,
                             NULL, NULL) < 0)) {
        check(0, "extension bind test set up");
        goto done;
    }
    expr = xp3Compile(sctx,
                      BAD_CAST "ex:bind(concat('constant ', 'of the caller'))",
                      NULL);
    check((expr != NULL) && (expr->constantCount > 0),
          "the argument is a constant of the caller");
    g = (expr != NULL) ? xp3Evaluate(expr, NULL, NULL) : NULL;
    xp3FreeExpr(expr);
    expr = NULL;
    check(g != NULL, "the extension returns the closure");
    if (g != NULL)
        checkCall(g, 0, NULL, NULL, 0, "string:constant of the caller");

done:
    xp3FreeSequence(g);
    xp3FreeExpr(expr);
    xp3FreeExpr(extBindExpr);
    extBindExpr = NULL;
    xp3FreeStaticContext(sctx);
    xp3FreeStaticContext(inner);
}

/*
 * Maps in the API
 */

/* ex:map($k, $v): a map of one entry, made from the arguments */
static xp3Sequence *
extMap(xp3FunctionCall *call, xp3Sequence **args, int count,
       void *userData) {
    xp3Error *err = NULL;
    xp3Sequence *map;

    (void) count;
    (void) userData;
    map = xp3NewMapSequence(&args[0], &args[1], 1, &err);
    if (err != NULL)
        xp3FunctionError(call, xp3ErrorNamespace(err), xp3ErrorCode(err),
                         xp3ErrorMessage(err));
    xp3ErrorFree(err);
    return(map);
}

/* The value of a key in the first item of seq, described */
static void
checkMapGet(const xp3Sequence *seq, const xp3Sequence *key,
            const char *expected, const char *what) {
    xp3Sequence *value = xp3SequenceMapGet(seq, 0, key);
    char actual[256];

    if (value == NULL) {
        check(0, what);
        return;
    }
    describe(value, actual, sizeof(actual));
    check(strcmp(actual, expected) == 0, what);
    xp3FreeSequence(value);
}

/* Build a map with xp3NewMapSequence(), and describe the error */
static void
checkNewMapError(xp3Sequence **keys, xp3Sequence **values, size_t count,
                 const char *expected, const char *what) {
    xp3Error *err = NULL;
    xp3Sequence *map = xp3NewMapSequence(keys, values, count, &err);

    check((map == NULL) && (err != NULL) &&
          (strcmp((const char *) xp3ErrorCode(err), expected) == 0), what);
    xp3FreeSequence(map);
    xp3ErrorFree(err);
}

/*
 * A map result read through the API, and a map built with
 * xp3NewMapSequence() bound to a variable
 */
static void
testMapApi(void) {
    const int64_t ints[] = { 1, 2 };
    const double one = 1.0;
    const double two = 2.0;
    const xmlChar *strs[] = { BAD_CAST "a", BAD_CAST "b" };
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3StaticContext *sctx = xp3NewStaticContext();
    xp3Sequence *result = NULL;
    xp3Sequence *keys[3] = { NULL, NULL, NULL };
    xp3Sequence *values[3] = { NULL, NULL, NULL };
    xp3Sequence *same[2];
    xp3Sequence *made = NULL;
    xp3Sequence *seq = NULL;
    xp3Sequence *found = NULL;
    xp3Error *err = NULL;
    char actual[256];
    size_t size = 7;

    keys[0] = xp3NewStringSequence(strs, 1);
    keys[1] = xp3NewIntegerSequence(ints, 1);
    keys[2] = xp3NewDoubleSequence(&two, 1);
    values[0] = xp3NewIntegerSequence(ints, 2);
    values[1] = xp3NewStringSequence(strs + 1, 1);
    values[2] = xp3NewStringSequence(strs, 2);
    if ((ctx == NULL) || (sctx == NULL) || (keys[0] == NULL) ||
        (keys[1] == NULL) || (keys[2] == NULL) || (values[0] == NULL) ||
        (values[1] == NULL) || (values[2] == NULL) ||
        (xp3DeclareVariable(sctx, NULL, BAD_CAST "m") < 0)) {
        check(0, "map API test set up");
        goto done;
    }

    /* Reading a result */
    result = evaluate(NULL, "map { 'a': 1, 2: (3, 4) }, 5");
    check((xp3SequenceMapSize(result, 0, &size) == 0) && (size == 2),
          "the size of a map");
    size = 7;
    check((xp3SequenceMapSize(result, 1, &size) < 0) && (size == 7) &&
          (xp3SequenceMapSize(result, 2, &size) < 0) &&
          (xp3SequenceMapSize(result, 0, NULL) < 0),
          "no size for an integer, a missing item or no output");
    seq = xp3SequenceMapKeys(result, 0);
    describe(seq, actual, sizeof(actual));
    check((seq != NULL) && (strcmp(actual, "integer:2 string:a") == 0),
          "the keys of a map, in map:keys order");
    check(xp3SequenceMapKeys(result, 1) == NULL, "no keys for an integer");
    checkMapGet(result, keys[2], "integer:3 integer:4",
                "a key by op:same-key");
    checkMapGet(result, keys[1], "", "an absent key");
    check((xp3SequenceMapGet(result, 0, values[0]) == NULL) &&
          (xp3SequenceMapGet(result, 0, NULL) == NULL) &&
          (xp3SequenceMapGet(result, 0, result) == NULL) &&
          (xp3SequenceMapGet(result, 1, keys[1]) == NULL),
          "no value for a key that isn't one atomic value, nor from "
          "an integer");

    /* Building one, and binding it */
    made = xp3NewMapSequence(keys, values, 2, &err);
    check((made != NULL) && (err == NULL), "a map made in the API");
    if (made != NULL) {
        xp3Expr *expr = xp3Compile(sctx, BAD_CAST "$m?a, $m(1.0), "
                                   "map:size($m), $m instance of "
                                   "map(xs:anyAtomicType, item()*)",
                                   NULL);

        if ((expr != NULL) &&
            (xp3BindVariable(ctx, NULL, BAD_CAST "m", made) == 0))
            found = xp3Evaluate(expr, ctx, NULL);
        describe(found, actual, sizeof(actual));
        check((found != NULL) &&
              (strcmp(actual, "integer:1 integer:2 string:b integer:2 "
                      "boolean:true") == 0),
              "a map bound to a variable");
        xp3FreeExpr(expr);
    }
    xp3FreeSequence(found);
    found = xp3NewMapSequence(NULL, NULL, 0, &err);
    check((xp3SequenceMapSize(found, 0, &size) == 0) && (size == 0) &&
          (err == NULL), "an empty map");
    check((xp3NewMapSequence(NULL, values, 1, NULL) == NULL) &&
          (xp3NewMapSequence(keys, values, (size_t) -1, &err) == NULL) &&
          (err == NULL), "missing pairs or too many");

    /* Errors */
    same[0] = keys[1];
    same[1] = xp3NewDoubleSequence(&one, 1);
    checkNewMapError(same, values, 2, "XQDY0137",
                     "1 and 1.0e0 are the same key");
    xp3FreeSequence(same[1]);
    checkNewMapError(values, values, 1, "XPTY0004",
                     "a key of two items");
    checkNewMapError(&result, values, 1, "XPTY0004",
                     "a key that is a map");

done:
    xp3FreeSequence(found);
    xp3FreeSequence(made);
    xp3FreeSequence(seq);
    xp3FreeSequence(result);
    xp3FreeSequence(keys[0]);
    xp3FreeSequence(keys[1]);
    xp3FreeSequence(keys[2]);
    xp3FreeSequence(values[0]);
    xp3FreeSequence(values[1]);
    xp3FreeSequence(values[2]);
    xp3FreeStaticContext(sctx);
    xp3FreeDynamicContext(ctx);
}

/*
 * An extension function may make a map of its arguments, constants of
 * its expression: the map gets copies, so it outlives the expression
 */
static void
testExtensionMakesMap(void) {
    xp3StaticContext *sctx = xp3NewStaticContext();
    xp3Expr *expr = NULL;
    xp3Sequence *map = NULL;
    xp3Sequence *key = NULL;
    const xmlChar *k = BAD_CAST "k";

    key = xp3NewStringSequence(&k, 1);
    if ((sctx == NULL) || (key == NULL) ||
        (xp3DeclareNamespace(sctx, BAD_CAST "ex", BAD_CAST EXT_NS) < 0) ||
        (xp3RegisterFunction(sctx, BAD_CAST "ex:map($k, $v)", 0, extMap,
                             NULL, NULL) < 0)) {
        check(0, "extension map test set up");
        goto done;
    }
    expr = xp3Compile(sctx, BAD_CAST "ex:map('k', concat('con', 'stant'))",
                      NULL);
    check((expr != NULL) && (expr->constantCount > 0),
          "the arguments are constants");
    if (expr != NULL)
        map = xp3Evaluate(expr, NULL, NULL);
    xp3FreeExpr(expr);
    expr = NULL;
    check(map != NULL, "the extension returns the map");
    if (map != NULL)
        checkMapGet(map, key, "string:constant",
                    "the map outlives the expression");
    xp3FreeSequence(map);
    map = NULL;
    expr = xp3Compile(sctx, BAD_CAST "ex:map((1, 2), 3)", NULL);
    if (expr != NULL) {
        xp3Error *err = NULL;

        map = xp3Evaluate(expr, NULL, &err);
        check((map == NULL) && (err != NULL) &&
              (strcmp((const char *) xp3ErrorCode(err), "XPTY0004") == 0),
              "the extension's error");
        xp3ErrorFree(err);
    }

done:
    xp3FreeSequence(map);
    xp3FreeSequence(key);
    xp3FreeExpr(expr);
    xp3FreeStaticContext(sctx);
}

/* The map API with each allocation failing in turn */
static void
testMapApiAllocationFailures(void) {
    const int64_t ints[] = { 1, 2, 3 };
    xp3Sequence *keys[3] = { NULL, NULL, NULL };
    xp3Sequence *values = xp3NewIntegerSequence(ints, 3);
    xp3Sequence *vals[3];
    size_t n;
    int i;

    for (n = 0; n < 3; n++) {
        keys[n] = xp3NewIntegerSequence(ints + n, 1);
        vals[n] = values;
    }
    if ((values == NULL) || (keys[0] == NULL) || (keys[1] == NULL) ||
        (keys[2] == NULL)) {
        check(0, "map API allocation test set up");
        goto done;
    }
    if (!xp3TestAllocInstall()) {
        xp3TestSkip("this libxml2 ignores xmlMemSetup()");
        xp3TestAllocRestore();
        goto done;
    }
    for (i = 0; i < 1000; i++) {
        xp3Error *err = NULL;
        xp3Sequence *map;
        xp3Sequence *got = NULL;
        xp3Sequence *mapKeys = NULL;
        int injected;

        xp3TestAllocFailAt(i);
        map = xp3NewMapSequence(keys, vals, 3, &err);
        if (map != NULL) {
            got = xp3SequenceMapGet(map, 0, keys[1]);
            mapKeys = xp3SequenceMapKeys(map, 0);
        }
        injected = xp3TestAllocFailed();
        xp3TestAllocFailAt(-1);

        if (!injected) {
            check((map != NULL) && (xp3SequenceLength(got) == 3) &&
                  (xp3SequenceLength(mapKeys) == 3),
                  "map API complete after allocation failures");
        } else {
            check((map != NULL) ||
                  ((err != NULL) && (strcmp((const char *) xp3ErrorCode(err),
                                            "NO_MEMORY") == 0)),
                  "a failed allocation in xp3NewMapSequence is NO_MEMORY");
        }
        xp3FreeSequence(mapKeys);
        xp3FreeSequence(got);
        xp3FreeSequence(map);
        xp3ErrorFree(err);
        if (!injected)
            break;
    }
    check(i > 0 && i < 1000, "map API allocation failure points exercised");
    xp3TestAllocRestore();

done:
    xp3FreeSequence(keys[0]);
    xp3FreeSequence(keys[1]);
    xp3FreeSequence(keys[2]);
    xp3FreeSequence(values);
}

/*
 * Arrays in the API
 */

/* A member of the first item of seq, described */
static void
checkArrayMember(const xp3Sequence *seq, size_t position,
                 const char *expected, const char *what) {
    xp3Sequence *member = xp3SequenceArrayMember(seq, 0, position);
    char actual[256];

    if (member == NULL) {
        check(0, what);
        return;
    }
    describe(member, actual, sizeof(actual));
    check(strcmp(actual, expected) == 0, what);
    xp3FreeSequence(member);
}

/*
 * An array result read through the API, and an array built with
 * xp3NewArraySequence() bound to a variable
 */
static void
testArrayApi(void) {
    const int64_t ints[] = { 1, 2 };
    const xmlChar *strs[] = { BAD_CAST "a" };
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3StaticContext *sctx = xp3NewStaticContext();
    xp3Sequence *result = NULL;
    xp3Sequence *members[3] = { NULL, NULL, NULL };
    xp3Sequence *withNull[2];
    xp3Sequence *made = NULL;
    xp3Sequence *found = NULL;
    xp3Error *err = NULL;
    char actual[256];
    size_t size = 7;

    members[0] = xp3NewIntegerSequence(ints, 2);
    members[1] = xp3NewIntegerSequence(NULL, 0);
    members[2] = xp3NewStringSequence(strs, 1);
    if ((ctx == NULL) || (sctx == NULL) || (members[0] == NULL) ||
        (members[1] == NULL) || (members[2] == NULL) ||
        (xp3DeclareVariable(sctx, NULL, BAD_CAST "a") < 0)) {
        check(0, "array API test set up");
        goto done;
    }

    /* Reading a result */
    result = evaluate(NULL, "[1, (2, 3), (), [4]], map {}, []");
    check(xp3SequenceItemKind(result, 0) == XP3_ITEM_ARRAY,
          "an array item");
    check((xp3SequenceArraySize(result, 0, &size) == 0) && (size == 4),
          "the size of an array");
    check((xp3SequenceArraySize(result, 2, &size) == 0) && (size == 0),
          "the size of an empty array");
    size = 7;
    check((xp3SequenceArraySize(result, 1, &size) < 0) && (size == 7) &&
          (xp3SequenceArraySize(result, 3, &size) < 0) &&
          (xp3SequenceArraySize(result, 0, NULL) < 0) &&
          (xp3SequenceArraySize(NULL, 0, &size) < 0),
          "no size for a map, a missing item, no output or NULL");
    checkArrayMember(result, 0, "integer:1", "the first member");
    checkArrayMember(result, 1, "integer:2 integer:3",
                     "a member of two items");
    checkArrayMember(result, 2, "", "an empty member");
    checkArrayMember(result, 3, "[integer:4]", "a member that is an array");
    check((xp3SequenceArrayMember(result, 0, 4) == NULL) &&
          (xp3SequenceArrayMember(result, 2, 0) == NULL) &&
          (xp3SequenceArrayMember(result, 1, 0) == NULL) &&
          (xp3SequenceArrayMember(NULL, 0, 0) == NULL),
          "no member past the end, of an empty array, of a map or of "
          "NULL");

    /* Building one, and binding it */
    made = xp3NewArraySequence(members, 3, &err);
    check((made != NULL) && (err == NULL), "an array made in the API");
    if (made != NULL) {
        xp3Expr *expr = xp3Compile(sctx, BAD_CAST "$a?*, $a(3), "
                                   "array:size($a), $a instance of "
                                   "array(xs:anyAtomicType*)", NULL);

        if ((expr != NULL) &&
            (xp3BindVariable(ctx, NULL, BAD_CAST "a", made) == 0))
            found = xp3Evaluate(expr, ctx, NULL);
        describe(found, actual, sizeof(actual));
        check((found != NULL) &&
              (strcmp(actual, "integer:1 integer:2 string:a string:a "
                      "integer:3 boolean:true") == 0),
              "an array bound to a variable");
        xp3FreeExpr(expr);
    }
    xp3FreeSequence(found);
    found = xp3NewArraySequence(NULL, 0, &err);
    check((xp3SequenceArraySize(found, 0, &size) == 0) && (size == 0) &&
          (err == NULL), "an empty array");
    withNull[0] = members[0];
    withNull[1] = NULL;
    check((xp3NewArraySequence(NULL, 1, &err) == NULL) && (err == NULL) &&
          (xp3NewArraySequence(withNull, 2, &err) == NULL) &&
          (err == NULL) &&
          (xp3NewArraySequence(members, (size_t) -1, &err) == NULL) &&
          (err == NULL), "missing members, a NULL member or too many");

done:
    xp3FreeSequence(found);
    xp3FreeSequence(made);
    xp3FreeSequence(result);
    xp3FreeSequence(members[0]);
    xp3FreeSequence(members[1]);
    xp3FreeSequence(members[2]);
    xp3FreeStaticContext(sctx);
    xp3FreeDynamicContext(ctx);
}

/* ex:array($a, $b): an array of two members, the arguments */
static xp3Sequence *
extArray(xp3FunctionCall *call, xp3Sequence **args, int count,
         void *userData) {
    xp3Error *err = NULL;
    xp3Sequence *array;

    (void) userData;
    array = xp3NewArraySequence(args, (size_t) count, &err);
    if (err != NULL)
        xp3FunctionError(call, xp3ErrorNamespace(err), xp3ErrorCode(err),
                         xp3ErrorMessage(err));
    xp3ErrorFree(err);
    return(array);
}

/*
 * An extension function may make an array of its arguments, constants
 * of its expression: the array gets copies, so it outlives the
 * expression
 */
static void
testExtensionMakesArray(void) {
    xp3StaticContext *sctx = xp3NewStaticContext();
    xp3Expr *expr = NULL;
    xp3Sequence *array = NULL;

    if ((sctx == NULL) ||
        (xp3DeclareNamespace(sctx, BAD_CAST "ex", BAD_CAST EXT_NS) < 0) ||
        (xp3RegisterFunction(sctx, BAD_CAST "ex:array($a, $b)", 0,
                             extArray, NULL, NULL) < 0)) {
        check(0, "extension array test set up");
        goto done;
    }
    expr = xp3Compile(sctx, BAD_CAST "ex:array(concat('con', 'stant'), "
                      "(1, 2))", NULL);
    check((expr != NULL) && (expr->constantCount > 0),
          "the arguments are constants");
    if (expr != NULL)
        array = xp3Evaluate(expr, NULL, NULL);
    xp3FreeExpr(expr);
    expr = NULL;
    check(array != NULL, "the extension returns the array");
    if (array != NULL) {
        checkArrayMember(array, 0, "string:constant",
                         "the array outlives the expression");
        checkArrayMember(array, 1, "integer:1 integer:2",
                         "a member of two items outlives the expression");
    }

done:
    xp3FreeSequence(array);
    xp3FreeExpr(expr);
    xp3FreeStaticContext(sctx);
}

/* The array API with each allocation failing in turn */
static void
testArrayApiAllocationFailures(void) {
    const int64_t ints[] = { 1, 2, 3 };
    xp3Sequence *members[3] = { NULL, NULL, NULL };
    size_t n;
    int i;

    for (n = 0; n < 3; n++)
        members[n] = xp3NewIntegerSequence(ints, n + 1);
    if ((members[0] == NULL) || (members[1] == NULL) ||
        (members[2] == NULL)) {
        check(0, "array API allocation test set up");
        goto done;
    }
    if (!xp3TestAllocInstall()) {
        xp3TestSkip("this libxml2 ignores xmlMemSetup()");
        xp3TestAllocRestore();
        goto done;
    }
    for (i = 0; i < 1000; i++) {
        xp3Error *err = NULL;
        xp3Sequence *array;
        xp3Sequence *got = NULL;
        int injected;

        xp3TestAllocFailAt(i);
        array = xp3NewArraySequence(members, 3, &err);
        if (array != NULL)
            got = xp3SequenceArrayMember(array, 0, 2);
        injected = xp3TestAllocFailed();
        xp3TestAllocFailAt(-1);

        if (!injected) {
            check((array != NULL) && (xp3SequenceLength(got) == 3),
                  "array API complete after allocation failures");
        } else {
            check((array != NULL) ||
                  ((err != NULL) && (strcmp((const char *) xp3ErrorCode(err),
                                            "NO_MEMORY") == 0)),
                  "a failed allocation in xp3NewArraySequence is "
                  "NO_MEMORY");
        }
        xp3FreeSequence(got);
        xp3FreeSequence(array);
        xp3ErrorFree(err);
        if (!injected)
            break;
    }
    check(i > 0 && i < 1000, "array API allocation failure points exercised");
    xp3TestAllocRestore();

done:
    xp3FreeSequence(members[0]);
    xp3FreeSequence(members[1]);
    xp3FreeSequence(members[2]);
}

/*
 * Extension functions that call function items back within the
 * evaluation, with xp3FunctionCallItem()
 */

static const char *const xp3CallBackNames[] = {
    "call-item", "recurse", "repeat", "keep-call", NULL
};

/* The functions of the call-back tests, with the prefix ex:, and $f */
static xp3StaticContext *
extCallBackContext(void) {
    xp3StaticContext *sctx = extContext(NULL, NULL, xp3CallBackNames);

    if ((sctx != NULL) &&
        (xp3DeclareVariable(sctx, NULL, BAD_CAST "f") < 0)) {
        xp3FreeStaticContext(sctx);
        return(NULL);
    }
    return(sctx);
}

static const xp3EvalCase xp3CallBackCases[] = {
    { "ex:call-item(upper-case#1, 'a')", "string:A" },
    { "let $k := 10 return ex:call-item(function($x) { $x + $k }, 1)",
      "integer:11" },
    { "ex:call-item(function($x) { ex:call-item(upper-case#1, $x) }, 'b')",
      "string:B" },
    { "ex:call-item(substring(?, 2), 'abc')", "string:bc" },
    /* The arguments are converted as in a dynamic call */
    { "ex:call-item(function($x as xs:integer) { $x }, 'a')",
      "error:XPTY0004" },
    { "ex:call-item(function($x as xs:double) { $x }, 1)", "double:1" },
    { "ex:call-item(1, 2)", "error:XPTY0004" },
    /* A map and an array are called as functions of one argument */
    { "ex:call-item(map { 1: 'm' }, 1), ex:call-item([10, 20], 2), "
      "ex:call-item([10, 20], xs:untypedAtomic('1'))",
      "string:m integer:20 integer:10" },
    { "ex:call-item([10, 20], 3)", "error:FOAY0001" },
    { "ex:call-item([10, 20], 'a')", "error:XPTY0004" },
    { "ex:call-item(map {}, (1, 2))", "error:XPTY0004" },
    { "ex:call-item(concat#2, 1)", "error:XPTY0004" },
    /* An error of the item is the error of the call */
    { "ex:call-item(function($x) { error(xs:QName('ex:boom')) }, 1)",
      "error:boom" },
    { "ex:repeat(function($i) { 1 idiv (3 - $i) }, 5)", "error:FOAR0001" },
    { "ex:repeat(function($i) { $i * 2 }, 3)", "integer:6" },
    /* Recursion through the extension ends at the depth limit */
    { "let $f := function($f, $n) { if ($n ge 10) then $n else "
      "ex:recurse($f, $n + 1) } return ex:recurse($f, 0)", "integer:10" },
    { "let $f := function($f, $n) { ex:recurse($f, $n + 1) } "
      "return ex:recurse($f, 0)", "error:XPDY0130" }
};

/*
 * An extension function calls the items it is given within the
 * evaluation: the calls count against its limits, recursion through
 * the extension ends with XPDY0130, and items of other expressions get
 * copies of the constants passed to them
 */
static void
testExtensionCallsBack(void) {
    xp3StaticContext *sctx = extCallBackContext();
    xp3StaticContext *plain = extCallBackContext();
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3Sequence *f = NULL;
    xp3Sequence *g = NULL;
    xp3Expr *expr = NULL;
    char actual[128];
    size_t i;

    if ((sctx == NULL) || (plain == NULL) || (ctx == NULL)) {
        check(0, "call-back test set up");
        goto done;
    }
    plain->noOptimize = 1;
    for (i = 0; i < sizeof(xp3CallBackCases) / sizeof(xp3CallBackCases[0]);
         i++) {
        checkEval(sctx, ctx, xp3CallBackCases[i].expr,
                  xp3CallBackCases[i].expected);
        checkEval(plain, ctx, xp3CallBackCases[i].expr,
                  xp3CallBackCases[i].expected);
    }

    /* The steps of the calls are the evaluation's */
    xp3SetMaxSteps(ctx, 1000);
    checkEval(sctx, ctx, "ex:repeat(function($i) { $i }, 100)",
              "integer:100");
    checkEval(sctx, ctx, "ex:repeat(function($i) { $i }, 2000)",
              "error:XPDY0130");
    xp3SetMaxSteps(ctx, 0);
    /* And so is the depth */
    xp3SetMaxDepth(ctx, 20);
    checkEval(sctx, ctx, "let $f := function($f, $n) { if ($n ge 10) "
              "then $n else ex:recurse($f, $n + 1) } return "
              "ex:recurse($f, 0)", "error:XPDY0130");
    xp3FreeDynamicContext(ctx);
    ctx = NULL;

    /* An item of another expression gets a copy of a constant of the
     * caller, so the closure it makes outlives the caller */
    f = evaluate(NULL, "function($s) { function() { $s } }");
    g = evaluateWithF(sctx, f, "ex:call-item($f, 'constant of the "
                      "caller')");
    xp3FreeSequence(f);
    f = NULL;
    checkCall(g, 0, NULL, NULL, 0, "string:constant of the caller");

    /* The result may be a constant of the expression; kept with
     * xp3SequenceRef(), it is a copy */
    expr = xp3Compile(sctx, BAD_CAST "ex:keep-call(function() "
                      "{ (1, 'a', 2.5) })", NULL);
    xp3FreeSequence(xp3Evaluate(expr, NULL, NULL));
    xp3FreeExpr(expr);
    expr = NULL;
    describe(extKept, actual, sizeof(actual));
    check(strcmp(actual, "integer:1 string:a decimal:2.5") == 0,
          "a kept result outlives its expression");
    xp3FreeSequence(extKept);
    extKept = NULL;

done:
    xp3FreeExpr(expr);
    xp3FreeSequence(g);
    xp3FreeSequence(f);
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(plain);
    xp3FreeStaticContext(sctx);
}

/* Copying a constant fails cleanly; a reference needs no memory */
static void
testSequenceRefAllocationFailures(void) {
    xp3Expr *expr = xp3Compile(NULL, BAD_CAST "(1, 'a', 2.5)", NULL);
    int64_t value = 1;
    xp3Sequence *plain = xp3NewIntegerSequence(&value, 1);
    xp3Sequence *copy;
    char actual[128];
    int i;

    if ((expr == NULL) || (expr->constantCount != 1) || (plain == NULL)) {
        check(0, "constant for the allocation-failure test");
        goto done;
    }
    if (!xp3TestAllocInstall()) {
        xp3TestSkip("this libxml2 ignores xmlMemSetup()");
        xp3TestAllocRestore();
        goto done;
    }
    for (i = 0; i < 1000; i++) {
        xp3TestAllocFailAt(i);
        copy = xp3SequenceRef(expr->constants[0]);
        if (!xp3TestAllocFailed()) {
            xp3TestAllocFailAt(-1);
            describe(copy, actual, sizeof(actual));
            check((copy != NULL) && (copy != expr->constants[0]) &&
                  (strcmp(actual, "integer:1 string:a decimal:2.5") == 0),
                  "a constant copied after allocation failures");
            xp3FreeSequence(copy);
            break;
        }
        xp3TestAllocFailAt(-1);
        check(copy == NULL, "a failed copy returns NULL");
    }
    check((i > 0) && (i < 1000), "xp3SequenceRef failure points exercised");
    xp3TestAllocFailAt(0);
    copy = xp3SequenceRef(plain);
    check((copy == plain) && !xp3TestAllocFailed(),
          "a reference to a sequence allocates nothing");
    xp3TestAllocFailAt(-1);
    xp3FreeSequence(copy);
    xp3TestAllocRestore();

done:
    xp3FreeSequence(plain);
    xp3FreeExpr(expr);
}

/*
 * Register, compile and evaluate with each allocation failing in turn,
 * as checkAllocationFailuresIn() does: the arguments are converted, the
 * implementations allocate their results, the results are converted,
 * and the errors they raise are allocated too.
 */
static const char *const xp3AllocExtension =
    "(ex:args(@a, ('a', x[1]), xs:byte(3)), ex:double('integer'), "
    "ex:string('node'), ex:det(2), ex:nondet(3), 2 => ex:f(), "
    "ex:decimal('2.50'), ex:untyped-integer('7'), ex:same((1, 'a')))";

static const char *const xp3AllocExtensionExpected =
    "string:double:1 | string:a string:one | byte:3 double:1 string:one "
    "integer:4 integer:6 string:one decimal:2.5 integer:7 integer:1 "
    "string:a";

static const char *const xp3AllocExtensionNames[] = {
    "args", "double", "string", "det", "nondet", "f", "decimal",
    "untyped-integer", "same", NULL
};

static const char *const xp3FailNames[] = { "fail", NULL };
static const char *const xp3FNames[] = { "f", NULL };
static const char *const xp3IntegerNames[] = { "integer", NULL };

/* The work with only the functions in names registered, so the loop
 * spends its time on the calls */
static xp3Sequence *
extensionWork(xmlDocPtr doc, const char *const *names, const char *text,
              char *code, size_t size) {
    xmlNodePtr root = xmlDocGetRootElement(doc);
    xp3StaticContext *sctx;
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3Sequence *result = NULL;
    xp3Expr *expr = NULL;
    xp3Error *err = NULL;
    int counter = 0;

    snprintf(code, size, "setup");
    sctx = extContext(root->children, &counter, names);
    if ((sctx == NULL) || (ctx == NULL) || (xp3SetContextNode(ctx, root) < 0))
        goto done;
    expr = xp3Compile(sctx, BAD_CAST text, &err);
    if (expr != NULL)
        result = xp3Evaluate(expr, ctx, &err);
    snprintf(code, size, "%s", (err != NULL) ?
             (const char *) xp3ErrorCode(err) : "");

done:
    xp3ErrorFree(err);
    xp3FreeExpr(expr);
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(sctx);
    return(result);
}

static void
checkExtensionAllocationFailures(const char *const *names,
                                 const char *text, const char *expected) {
    xmlDocPtr doc = parseDoc(xp3TestDoc);
    xp3Sequence *result;
    char actual[1024];
    char code[64];
    int i;

    if (doc == NULL)
        return;
    result = extensionWork(doc, names, text, code, sizeof(code));
    describeOutcome(result, code, actual, sizeof(actual));
    check(strcmp(actual, expected) == 0, text);
    if (strcmp(actual, expected) != 0)
        fprintf(stderr, "  actual: %s\n", actual);
    xp3FreeSequence(result);

    if (!xp3TestAllocInstall()) {
        xp3TestSkip("this libxml2 ignores xmlMemSetup()");
        xp3TestAllocRestore();
        xmlFreeDoc(doc);
        return;
    }
    for (i = 0; i < 5000; i++) {
        int injected;

        xp3TestAllocFailAt(i);
        result = extensionWork(doc, names, text, code, sizeof(code));
        injected = xp3TestAllocFailed();
        xp3TestAllocFailAt(-1);

        describeOutcome(result, code, actual, sizeof(actual));
        if (!injected) {
            check(strcmp(actual, expected) == 0,
                  "extension calls complete after allocation failures");
            xp3FreeSequence(result);
            break;
        }
        check(result == NULL, "a failed allocation fails the extension call");
        check((strcmp(code, "NO_MEMORY") == 0) ||
              (strcmp(code, "setup") == 0),
              "a failed allocation in an extension call reports NO_MEMORY");
        xp3FreeSequence(result);
    }
    check(i > 0 && i < 5000, "extension allocation failure points exercised");
    xp3TestAllocRestore();
    xmlFreeDoc(doc);
}

static void
testExtensionAllocationFailures(void) {
    checkExtensionAllocationFailures(xp3AllocExtensionNames,
                                     xp3AllocExtension,
                                     xp3AllocExtensionExpected);
    checkExtensionAllocationFailures(xp3FailNames, "ex:fail('user')",
                                     "error:oops");
    checkExtensionAllocationFailures(xp3IntegerNames, "ex:integer('string')",
                                     "error:XPTY0004");
    /* Calling items back with xp3FunctionCallItem() */
    checkExtensionAllocationFailures(xp3CallBackNames,
                                     "ex:call-item(function($x) "
                                     "{ $x || 'b' }, 'a'), "
                                     "ex:repeat(substring('abc', ?), 2)",
                                     "string:ab string:bc");
    checkExtensionAllocationFailures(xp3CallBackNames,
                                     "ex:call-item(function($x as "
                                     "xs:integer) { $x }, 'a')",
                                     "error:XPTY0004");
    checkExtensionAllocationFailures(xp3CallBackNames,
                                     "ex:call-item([10, 20], 2), "
                                     "ex:call-item(map { 'k': 'v' }, 'k')",
                                     "integer:20 string:v");
    /* Extension functions as items, with the copy of the registry that
     * fn:function-lookup searches */
    checkExtensionAllocationFailures(xp3FNames,
                                     "ex:f#1(1), ex:f(?)(2), "
                                     "function-lookup(xs:QName('ex:f'), "
                                     "0)(), function-name(ex:f#0)",
                                     "string:one string:one string:zero "
                                     "QName:ex:f");
}
/*
 * Numbers longer than the buffer for parsing them with a decimal comma:
 * a decimal promoted to a double, a cast to xs:float and a double
 * literal. Their last digit decides the rounding.
 */
static const char *const xp3LocaleExpr =
    "(xs:decimal('2.5000000000000000000000000000000000000000000000000000"
    "0000000000000001') * 1e0, "
    "xs:float('16777217.000000000000000000000000000000000000000000000000"
    "00000000001'), "
    "9007199254740993.000000000000000000000000000000000000000000000000000"
    "1e0)";

static const char *const xp3LocaleExpected =
    "double:2.5 float:1.6777218E7 double:9.007199254740994E15";

/* The same results under a locale with a decimal comma */
static void
testLocale(void) {
    const char *names[] = { "de_DE.UTF-8", "de_DE.utf8", "de_DE",
                            "fr_FR.UTF-8", "fr_FR.utf8" };
    size_t i;

    checkEval(NULL, NULL, xp3LocaleExpr, xp3LocaleExpected);
    for (i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (setlocale(LC_NUMERIC, names[i]) != NULL)
            break;
    }
    if (i == sizeof(names) / sizeof(names[0]) ||
        strcmp(localeconv()->decimal_point, ",") != 0) {
        xp3TestSkip("no locale with a decimal comma");
        setlocale(LC_NUMERIC, "C");
        return;
    }
    checkEval(NULL, NULL, xp3LocaleExpr, xp3LocaleExpected);
    checkAllocationFailures(xp3LocaleExpr, xp3LocaleExpected);
    setlocale(LC_NUMERIC, "C");
}

int
main(void) {
    xmlInitParser();

    XP3_TEST_RUN(testCases);
    XP3_TEST_RUN(testConstants);
    XP3_TEST_RUN(testRandomPaths);
    XP3_TEST_RUN(testEffectiveBoolean);
    XP3_TEST_RUN(testHugeLiteral);
    XP3_TEST_RUN(testHugeNumbers);
    XP3_TEST_RUN(testExactDecimals);
    XP3_TEST_RUN(testQNameComparison);
    XP3_TEST_RUN(testManyBindings);
    XP3_TEST_RUN(testFocus);
    XP3_TEST_RUN(testFunctionFocus);
    XP3_TEST_RUN(testAggregateLevels);
    XP3_TEST_RUN(testStringLevels);
    XP3_TEST_RUN(testDeepEqual);
    XP3_TEST_RUN(testNodeNames);
    XP3_TEST_RUN(testTreeShape);
    XP3_TEST_RUN(testPath);
    XP3_TEST_RUN(testNamespaces);
    XP3_TEST_RUN(testUris);
    XP3_TEST_RUN(testGenerateId);
    XP3_TEST_RUN(testDeepTrees);
    XP3_TEST_RUN(testTreeShapeSteps);
    XP3_TEST_RUN(testPathSteps);
    XP3_TEST_RUN(testNamespaceSteps);
    XP3_TEST_RUN(testBaseUriSteps);
    XP3_TEST_RUN(testSortKeySteps);
    XP3_TEST_RUN(testMapChains);
    XP3_TEST_RUN(testArrayChains);
    XP3_TEST_RUN(testUserErrors);
    XP3_TEST_RUN(testTreeChange);
    XP3_TEST_RUN(testInvalidUtf8);
    XP3_TEST_RUN(testInvalidUtf8Matching);
    XP3_TEST_RUN(testVariables);
    XP3_TEST_RUN(testLimits);
    XP3_TEST_RUN(testStepLimit);
    XP3_TEST_RUN(testDepthLimit);
    XP3_TEST_RUN(testLimitErrorCode);
    XP3_TEST_RUN(testStringSteps);
    XP3_TEST_RUN(testArrayMessages);
    XP3_TEST_RUN(testCollationMessages);
    XP3_TEST_RUN(testRegexSteps);
    XP3_TEST_RUN(testRegexCache);
    XP3_TEST_RUN(testRegexCompileSteps);
    XP3_TEST_RUN(testRegexFolding);
    XP3_TEST_RUN(testBoolean);
    XP3_TEST_RUN(testErrorPositions);
    XP3_TEST_RUN(testSequences);
    XP3_TEST_RUN(testReadingItems);
    XP3_TEST_RUN(testBuildingSequences);
    XP3_TEST_RUN(testAtomicSequences);
    XP3_TEST_RUN(testBindingAllocationFailures);
    XP3_TEST_RUN(testFunctionItemNames);
    XP3_TEST_RUN(testCallFunction);
    XP3_TEST_RUN(testCrossExpressionCaptures);
    XP3_TEST_RUN(testPartialOfAnotherExpression);
    XP3_TEST_RUN(testCapturedConstants);
    XP3_TEST_RUN(testAllocationFailures);
    XP3_TEST_RUN(testCallFunctionAllocationFailures);
    XP3_TEST_RUN(testExtensionFunctions);
    XP3_TEST_RUN(testExtensionErrors);
    XP3_TEST_RUN(testExtensionUserData);
    XP3_TEST_RUN(testExtensionFolding);
    XP3_TEST_RUN(testExtensionAfterFree);
    XP3_TEST_RUN(testExtensionLimits);
    XP3_TEST_RUN(testExtensionKeep);
    XP3_TEST_RUN(testExtensionCallsItem);
    XP3_TEST_RUN(testExtensionBindsArgument);
    XP3_TEST_RUN(testMapApi);
    XP3_TEST_RUN(testExtensionMakesMap);
    XP3_TEST_RUN(testMapApiAllocationFailures);
    XP3_TEST_RUN(testArrayApi);
    XP3_TEST_RUN(testExtensionMakesArray);
    XP3_TEST_RUN(testArrayApiAllocationFailures);
    XP3_TEST_RUN(testExtensionCallsBack);
    XP3_TEST_RUN(testSequenceRefAllocationFailures);
    XP3_TEST_RUN(testExtensionAllocationFailures);
    XP3_TEST_RUN(testDateTimes);
    XP3_TEST_RUN(testDateTimeContext);
    XP3_TEST_RUN(testDateTimeFolding);
    XP3_TEST_RUN(testSortTimezones);
    XP3_TEST_RUN(testLocale);

    return(xp3TestDone());
}
