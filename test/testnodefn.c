/*
 * testnodefn.c: tests for the functions that build nodes and for
 * fn:xml-to-json
 *
 * fn:analyze-string, fn:json-to-xml, fn:xml-to-json, fn:parse-xml and
 * fn:parse-xml-fragment. A result is described item by item, separated
 * by spaces: a node as libxml2 serializes it, a document node as
 * "document(...)" around its children, an atomic value as
 * "type:value", or "error:CODE". Every case is evaluated optimized and
 * without optimizing, with the static base URI BASE.
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <libxml/parser.h>
#include <libxml/parserInternals.h>
#include <libxml/tree.h>
#include <libxml/xmlmemory.h>

#include <libxpath3/xpath3.h>
#include "private/xp3context.h"
#include "private/xp3static.h"
#include "private/xp3types.h"
#include "private/xp3value.h"
#include "testalloc.h"
#include "testtap.h"

#define BASE "http://example.com/dir/index.xml"
#define FN "http://www.w3.org/2005/xpath-functions"

/* The start of the result element of fn:analyze-string */
#define RESULT "<analyze-string-result xmlns=\"" FN "\">"
#define RESULT_END "</analyze-string-result>"

/* The files the external references of the parse-xml cases point to,
 * written to the current directory by testNothingLoaded() */
#define EXT_DTD "testnodefn-ext.dtd"
#define EXT_ENTITY "testnodefn-ext.ent"
#define EXT_PARAMETER "testnodefn-ext-pe.ent"

static void
check(int cond, const char *what) {
    xp3TestCheck(cond, what);
}

/*
 * Describing results
 */

typedef struct {
    char *out;
    size_t size;
    size_t used;
    int noMemory;
} xp3Text;

static void
put(xp3Text *text, const char *str) {
    size_t len = strlen(str);

    if (text->used < text->size) {
        size_t room = text->size - text->used - 1;
        size_t copied = (len < room) ? len : room;

        memcpy(text->out + text->used, str, copied);
        text->out[text->used + copied] = 0;
    }
    text->used += len;
}

/* A node as libxml2 serializes it, a document as its children */
static void
putNode(xp3Text *text, xmlNodePtr node) {
    xmlBufferPtr buf;
    xmlNodePtr child;

    if (node->type == XML_DOCUMENT_NODE) {
        put(text, "document(");
        for (child = node->children; child != NULL; child = child->next)
            putNode(text, child);
        put(text, ")");
        return;
    }
    buf = xmlBufferCreate();
    if ((buf == NULL) || (xmlNodeDump(buf, node->doc, node, 0, 0) < 0)) {
        text->noMemory = 1;
    } else {
        put(text, (const char *) xmlBufferContent(buf));
    }
    xmlBufferFree(buf);
}

static void
putItem(xp3Text *text, const xp3Value *value, uint64_t index) {
    xmlChar *str;
    xp3Item item;

    if (xp3ValueItemAt(value, index, &item) <= 0) {
        text->noMemory = 1;
        return;
    }
    if (item.kind == XP3_ITEM_NODE) {
        putNode(text, item.u.node);
    } else if (item.kind == XP3_ITEM_ATOMIC) {
        str = xp3SequenceStringValue(value, (size_t) index);
        put(text, (const char *) xp3TypeLocalName(item.u.atomic->type));
        put(text, ":");
        if (str != NULL)
            put(text, (const char *) str);
        else
            text->noMemory = 1;
        xmlFree(str);
    } else {
        put(text, "?");
    }
    xp3ItemUnref(item);
}

/* A result: its items separated by spaces, "" if it is empty */
static void
describe(const xp3Sequence *seq, char *out, size_t size) {
    xp3Text text;
    uint64_t i;

    text.out = out;
    text.size = size;
    text.used = 0;
    text.noMemory = 0;
    out[0] = 0;
    for (i = 0; i < xp3ValueCount(seq); i++) {
        if (i > 0)
            put(&text, " ");
        putItem(&text, seq, i);
    }
    if (text.noMemory)
        snprintf(out, size, "error:NO_MEMORY");
}

/*
 * Evaluating
 */

/* Compile and evaluate once, and describe the result or the error */
static void
run(const xp3StaticContext *sctx, const char *expr, char *out,
    size_t size) {
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3Error *err = NULL;
    xp3Expr *compiled = NULL;
    xp3Sequence *result = NULL;

    if (ctx == NULL) {
        snprintf(out, size, "error:NO_MEMORY");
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

/* A static context at a level, with the static base URI BASE */
static xp3StaticContext *
newContext(xp3LanguageLevel level) {
    xp3StaticContext *sctx = xp3NewStaticContext();

    if ((sctx == NULL) ||
        (xp3SetStaticContextLanguageLevel(sctx, level) < 0) ||
        (xp3SetBaseURI(sctx, BAD_CAST BASE) < 0)) {
        xp3FreeStaticContext(sctx);
        return(NULL);
    }
    return(sctx);
}

typedef struct {
    const char *expr;
    const char *expected;
} xp3NodeFnCase;

/* Evaluate cases optimized and without optimizing, and compare */
static void
checkCases(xp3LanguageLevel level, const xp3NodeFnCase *cases,
           size_t count) {
    xp3StaticContext *sctx = newContext(level);
    size_t i;

    if (sctx == NULL) {
        check(0, "static context created");
        return;
    }
    for (i = 0; i < count; i++) {
        int optimize;

        for (optimize = 1; optimize >= 0; optimize--) {
            const char *how = "";
            char actual[2048];

            if (!optimize)
                how = " unoptimized";
            sctx->noOptimize = !optimize;
            run(sctx, cases[i].expr, actual, sizeof(actual));
            if (strcmp(actual, cases[i].expected) != 0)
                xp3TestFail("%s%s\n  expected: %s\n  actual:   %s",
                            cases[i].expr, how, cases[i].expected,
                            actual);
        }
    }
    xp3FreeStaticContext(sctx);
}

#define CHECK_CASES(level, cases) \
    checkCases(level, cases, sizeof(cases) / sizeof((cases)[0]))

/*
 * fn:analyze-string (F&O 3.1, 5.6.6)
 */

static const xp3NodeFnCase analyzeCases[] = {
    /* Matches and the parts between them, at least a character each */
    { "analyze-string('xaybz', 'a|b')",
      RESULT "<non-match>x</non-match><match>a</match>"
      "<non-match>y</non-match><match>b</match><non-match>z</non-match>"
      RESULT_END },
    { "analyze-string('aab', 'a')",
      RESULT "<match>a</match><match>a</match><non-match>b</non-match>"
      RESULT_END },
    /* The empty sequence and the empty string: no children */
    { "analyze-string((), 'a')",
      "<analyze-string-result xmlns=\"" FN "\"/>" },
    { "analyze-string('', 'a')",
      "<analyze-string-result xmlns=\"" FN "\"/>" },
    { "analyze-string('b', 'a')",
      RESULT "<non-match>b</non-match>" RESULT_END },
    /* A group that takes no part is left out, one with an empty
     * capture is an empty element */
    { "analyze-string('ab', '(a)|(b)')",
      RESULT "<match><group nr=\"1\">a</group></match>"
      "<match><group nr=\"2\">b</group></match>" RESULT_END },
    { "analyze-string('b', '(b)(x?)')",
      RESULT "<match><group nr=\"1\">b</group><group nr=\"2\"/></match>"
      RESULT_END },
    /* A repeated group keeps its last capture */
    { "analyze-string('abab', '(ab)+')",
      RESULT "<match>ab<group nr=\"1\">ab</group></match>" RESULT_END },
    /* Nested groups */
    { "analyze-string('abc', '((a)(b))c')",
      RESULT "<match><group nr=\"1\"><group nr=\"2\">a</group>"
      "<group nr=\"3\">b</group></group>c</match>" RESULT_END },
    { "analyze-string('xaby', 'x((a)b)y')",
      RESULT "<match>x<group nr=\"1\"><group nr=\"2\">a</group>b</group>"
      "y</match>" RESULT_END },
    /* An inner capture outside the outer one: siblings in position
     * order (D99) */
    { "analyze-string('ab', '((a)|b)+')",
      RESULT "<match><group nr=\"2\">a</group><group nr=\"1\">b</group>"
      "</match>" RESULT_END },
    { "analyze-string('aba', '(a|(b))+')",
      RESULT "<match>a<group nr=\"2\">b</group><group nr=\"1\">a</group>"
      "</match>" RESULT_END },
    /* ... nested in a group further out that contains it */
    { "analyze-string('abc', '(((a)|b)+)c')",
      RESULT "<match><group nr=\"1\"><group nr=\"3\">a</group>"
      "<group nr=\"2\">b</group></group>c</match>" RESULT_END },
    /* Flags, back-references and the q flag */
    { "analyze-string('aXa', 'x', 'i')",
      RESULT "<non-match>a</non-match><match>X</match>"
      "<non-match>a</non-match>" RESULT_END },
    { "analyze-string('a+(b)', '+(b)', 'q')",
      RESULT "<non-match>a</non-match><match>+(b)</match>" RESULT_END },
    { "analyze-string('aab', '(a)\\1')",
      RESULT "<match><group nr=\"1\">a</group>a</match>"
      "<non-match>b</non-match>" RESULT_END },
    { "analyze-string('a\nb', '^.$', 'm')",
      RESULT "<match>a</match><non-match>\n</non-match><match>b</match>"
      RESULT_END },
    /* Errors */
    { "analyze-string('a', '')", "error:FORX0003" },
    { "analyze-string('a', 'x*')", "error:FORX0003" },
    { "analyze-string('a', '(')", "error:FORX0002" },
    { "analyze-string('a', 'a', 'z')", "error:FORX0001" },
    { "analyze-string('', 'x*')", "error:FORX0003" },
    /* A parentless element in the fn namespace, untyped, whose base URI
     * is the static base URI and whose document URI is absent */
    { "let $r := analyze-string('a', 'a') return ($r is root($r), "
      "count($r/..), base-uri($r), empty(document-uri(root($r))))",
      "boolean:true integer:0 anyURI:" BASE " boolean:true" },
    { "analyze-string('a', 'a') instance of "
      "element(fn:analyze-string-result, xs:untyped)", "boolean:true" },
    { "sort(in-scope-prefixes(analyze-string('a', 'a')))",
      "string: string:xml" },
    { "data(analyze-string('a', '(a)')//@nr) instance of "
      "xs:untypedAtomic", "boolean:true" },
    { "analyze-string('a', 'a')/(/)", "error:XPDY0050" },
    { "analyze-string('a', 'a')//fn:match/(//fn:match)", "error:XPDY0050" },
    /* Each call builds a new tree */
    { "analyze-string('a', 'a') is analyze-string('a', 'a')",
      "boolean:false" },
    { "deep-equal(analyze-string('a', 'a'), analyze-string('a', 'a'))",
      "boolean:true" },
    { "let $f := analyze-string#2 return $f('a', 'a') is $f('a', 'a')",
      "boolean:false" },
    { "string(analyze-string('hello world', 'o'))",
      "string:hello world" },
    { "analyze-string('abc', 'b') ! (node-name(*[1]), "
      "namespace-uri(*[2]))",
      "QName:non-match anyURI:" FN }
};

static void
testAnalyzeString(void) {
    static const xp3NodeFnCase level30[] = {
        { "analyze-string('ab', 'b')",
          RESULT "<non-match>a</non-match><match>b</match>" RESULT_END }
    };
    static const xp3NodeFnCase level20[] = {
        { "analyze-string('ab', 'b')", "error:XPST0017" }
    };

    CHECK_CASES(XP3_XPATH_31, analyzeCases);
    CHECK_CASES(XP3_XPATH_30, level30);
    CHECK_CASES(XP3_XPATH_20, level20);
}

/*
 * fn:json-to-xml (F&O 3.1, 17.5.3)
 */

static const xp3NodeFnCase jsonToXmlCases[] = {
    /* The elements of 17.4.2, with keys, and numbers as written */
    { "json-to-xml('{\"a\": [1, 2.0e0, -0, true, false, null, \"x\"], "
      "\"b\": {}, \"c\": []}')",
      "document(<map xmlns=\"" FN "\"><array key=\"a\"><number>1</number>"
      "<number>2.0e0</number><number>-0</number><boolean>true</boolean>"
      "<boolean>false</boolean><null/><string>x</string></array>"
      "<map key=\"b\"/><array key=\"c\"/></map>)" },
    { "json-to-xml('1')",
      "document(<number xmlns=\"" FN "\">1</number>)" },
    { "json-to-xml(' \"\" ')",
      "document(<string xmlns=\"" FN "\"/>)" },
    { "json-to-xml('null')", "document(<null xmlns=\"" FN "\"/>)" },
    { "json-to-xml(())", "" },
    { "json-to-xml((), map{'liberal': 'x'})", "" },
    /* Duplicates: retain by default, use-first and reject */
    { "json-to-xml('{\"a\": 1, \"a\": 2}')",
      "document(<map xmlns=\"" FN "\"><number key=\"a\">1</number>"
      "<number key=\"a\">2</number></map>)" },
    { "json-to-xml('{\"a\": 1, \"b\": 2, \"a\": {\"c\": [3]}}', "
      "map{'duplicates': 'use-first'})",
      "document(<map xmlns=\"" FN "\"><number key=\"a\">1</number>"
      "<number key=\"b\">2</number></map>)" },
    { "json-to-xml('{\"a\": 1, \"a\": 2}', map{'duplicates': 'reject'})",
      "error:FOJS0003" },
    { "json-to-xml('{\"a\\u0000\": 1, \"a\\u0001\": 2}', "
      "map{'duplicates': 'reject'})", "error:FOJS0003" },
    { "json-to-xml('{\"a\\n\": 1, \"a\\u000A\": 2}', "
      "map{'duplicates': 'reject', 'escape': true()})", "error:FOJS0003" },
    /* escape: escaped and escaped-key only where an escape is kept */
    { "json-to-xml('[\"a\\u0001\\/\\\"\", \"\\\\\", \"\\u001f\\u007f"
      "\\u0085\\u00A0\\b\\f\", \"\\uda00\", \"\\ud834\\udd1e\", \"\\q\"]', "
      "map{'escape': true(), 'liberal': true()})",
      "document(<array xmlns=\"" FN "\">"
      "<string escaped=\"true\">a\\u0001/\"</string>"
      "<string escaped=\"true\">\\\\</string>"
      "<string escaped=\"true\">\\u001F\\u007F\\u0085\xC2\xA0\\b\\f"
      "</string><string escaped=\"true\">\\uDA00</string>"
      "<string>\xF0\x9D\x84\x9E</string><string>q</string></array>)" },
    { "json-to-xml('{\"a\\nb\": 1, \"c\": 2}', map{'escape': true()})",
      "document(<map xmlns=\"" FN "\"><number key=\"a\\nb\" "
      "escaped-key=\"true\">1</number><number key=\"c\">2</number>"
      "</map>)" },
    /* Without escape, characters XML doesn't allow are replaced */
    { "json-to-xml('[\"\\u0000\"]')",
      "document(<array xmlns=\"" FN "\"><string>\xEF\xBF\xBD</string>"
      "</array>)" },
    { "json-to-xml('[\"\\u0008\"]', map{'fallback': "
      "function($s) { '[' || $s || ']' }})",
      "document(<array xmlns=\"" FN "\"><string>[\\u0008]</string>"
      "</array>)" },
    /* liberal: numbers keep their text */
    { "json-to-xml('[01, +1, .5, 1.,]', map{'liberal': true()})",
      "document(<array xmlns=\"" FN "\"><number>01</number>"
      "<number>+1</number><number>.5</number><number>1.</number>"
      "</array>)" },
    /* Options and errors, in the order of D100 */
    { "json-to-xml('[1', map{'duplicates': 'x'})", "error:FOJS0005" },
    { "json-to-xml('[1]', map{'duplicates': 'use-last'})",
      "error:FOJS0005" },
    { "json-to-xml('[1]', map{'validate': true()})", "error:FOJS0004" },
    { "json-to-xml('[1]', map{'validate': true(), "
      "'duplicates': 'retain'})", "error:FOJS0004" },
    { "json-to-xml('[1]', map{'validate': true(), 'duplicates': 'x'})",
      "error:FOJS0005" },
    { "json-to-xml('[1]', map{'validate': false()})",
      "document(<array xmlns=\"" FN "\"><number>1</number></array>)" },
    { "json-to-xml('[1]', map{'escape': true(), "
      "'fallback': function($s) { $s }})", "error:FOJS0005" },
    { "json-to-xml('[1]', map{'escape': false(), "
      "'fallback': function($s) { $s }})",
      "document(<array xmlns=\"" FN "\"><number>1</number></array>)" },
    { "json-to-xml('[1]', map{'liberal': 'yes'})", "error:XPTY0004" },
    { "json-to-xml('[1]', map{'validate': 'x'})", "error:XPTY0004" },
    { "json-to-xml('[1,')", "error:FOJS0001" },
    { "json-to-xml('[1] x')", "error:FOJS0001" },
    /* The document: base URI, no document URI, untyped, new each call */
    { "let $d := json-to-xml('{\"a\": 1}') return (base-uri($d), "
      "empty(document-uri($d)), $d/*/*/@key instance of "
      "attribute(*, xs:untypedAtomic), $d/* instance of "
      "element(fn:map, xs:untyped))",
      "anyURI:" BASE " boolean:true boolean:true boolean:true" },
    { "json-to-xml('1') is json-to-xml('1')", "boolean:false" },
    { "json-to-xml('{\"a\": 1}')/*/*/@key/(/)/*/local-name()",
      "string:map" }
};

static void
testJsonToXml(void) {
    static const xp3NodeFnCase level30[] = {
        { "json-to-xml('1')", "error:XPST0017" }
    };

    CHECK_CASES(XP3_XPATH_31, jsonToXmlCases);
    CHECK_CASES(XP3_XPATH_30, level30);
}

/*
 * fn:xml-to-json (F&O 3.1, 17.5.4)
 */

/* An element of the fn namespace, parsed */
#define J(xml) "parse-xml('<j:" xml "')/*"
#define JNS " xmlns:j=\"" FN "\""

static const xp3NodeFnCase xmlToJsonCases[] = {
    { "xml-to-json(json-to-xml('{\"a\": [1, true, null, \"x\"], "
      "\"b\": {}}'))",
      "string:{\"a\":[1,true,null,\"x\"],\"b\":{}}" },
    { "xml-to-json(())", "" },
    { "xml-to-json((), map{'indent': 'x'})", "" },
    /* indent: Saxon's layout (D100) */
    { "xml-to-json(json-to-xml('{\"a\":[1,2,{\"b\":null,\"c\":\"x\"}],"
      "\"d\":{},\"e\":[]}'), map{'indent': true()})",
      "string:\n { \"a\" : \n  [ 1,\n   2,\n   \n   { \"b\" : null,\n"
      "    \"c\" : \"x\" } ],\n  \"d\" : \n  {  },\n  \"e\" : \n  [  ] }" },
    { "xml-to-json(json-to-xml('[[],{},[1]]'), map{'indent': true()})",
      "string:\n [ \n  [  ],\n  \n  {  },\n  \n  [ 1 ] ]" },
    { "string-to-codepoints(xml-to-json(json-to-xml('{\"a\":[1]}'), "
      "map{'indent': true()})) => string-join(' ')",
      "string:10 32 123 32 34 97 34 32 58 32 10 32 32 91 32 49 32 93 32 "
      "125" },
    { "xml-to-json(json-to-xml('\"x\"'), map{'indent': true()})",
      "string:\"x\"" },
    { "xml-to-json(json-to-xml('{\"a\":1}'), map{'indent': false()})",
      "string:{\"a\":1}" },
    { "xml-to-json(json-to-xml('{\"a\":1}'), "
      "map{'indent': xs:untypedAtomic('true')})",
      "string:\n { \"a\" : 1 }" },
    { "xml-to-json(json-to-xml('1'), map{'indent': 'yes'})",
      "error:XPTY0004" },
    { "xml-to-json(json-to-xml('1'), map{'indent': ()})",
      "error:XPTY0004" },
    { "xml-to-json(json-to-xml('1'), map{'foo': 'bar'})", "string:1" },
    /* Escaping, the solidus only in content marked escaped (D101) */
    { "xml-to-json(json-to-xml('[\"a/b\", \"\\t\\r\\u0085\\\\\\\"\", "
      "\"\\u2028\\ud834\\udd1e\"]'))",
      "string:[\"a/b\",\"\\t\\r\\u0085\\\\\\\"\",\"\xE2\x80\xA8"
      "\xF0\x9D\x84\x9E\"]" },
    { "xml-to-json(" J("string" JNS " escaped=\"true\">a/b\\n\\uda00"
      "&quot;&apos;&#9;</j:string>") ")",
      "string:\"a\\/b\\n\\uda00\\\"'\\t\"" },
    { "xml-to-json(" J("map" JNS "><j:string key=\"/\\/\" "
      "escaped-key=\"true\">x</j:string></j:map>") ")",
      "string:{\"\\/\\/\":\"x\"}" },
    { "xml-to-json(" J("string" JNS " escaped=\"true\">\\q</j:string>")
      ")", "error:FOJS0007" },
    { "xml-to-json(" J("string" JNS " escaped=\"1\">\\u12</j:string>")
      ")", "error:FOJS0007" },
    { "xml-to-json(" J("string" JNS " escaped=\" true \">a\\</j:string>")
      ")", "error:FOJS0007" },
    { "xml-to-json(" J("map" JNS "><j:null key=\"\\x\" "
      "escaped-key=\"true\"/></j:map>") ")", "error:FOJS0007" },
    /* Numbers through xs:double, booleans through xs:boolean */
    { "xml-to-json(json-to-xml('[1.0, 1e6, 0.000001, 0.0000001, -0, "
      "123456789012345678, 1e-400, -1e-400, 007, .5, 5., +1]', "
      "map{'liberal': true()}))",
      "string:[1,1.0E6,0.000001,1.0E-7,-0,1.2345678901234568E17,0,-0,7,"
      "0.5,5,1]" },
    { "xml-to-json(" J("number" JNS "> 12 </j:number>") ")",
      "string:12" },
    { "xml-to-json(json-to-xml('[1e400]'))", "error:FOJS0006" },
    { "xml-to-json(" J("number" JNS ">INF</j:number>") ")",
      "error:FOJS0006" },
    { "xml-to-json(" J("number" JNS ">NaN</j:number>") ")",
      "error:FOJS0006" },
    { "xml-to-json(" J("number" JNS ">abc</j:number>") ")",
      "error:FOJS0006" },
    { "xml-to-json(" J("number" JNS "/>") ")", "error:FOJS0006" },
    { "xml-to-json(" J("array" JNS "><j:boolean> 1 </j:boolean>"
      "<j:boolean>0</j:boolean><j:boolean>true</j:boolean></j:array>") ")",
      "string:[true,false,true]" },
    { "xml-to-json(" J("boolean" JNS ">yes</j:boolean>") ")",
      "error:FOJS0006" },
    { "xml-to-json(" J("boolean" JNS ">TRUE</j:boolean>") ")",
      "error:FOJS0006" },
    /* What is ignored: comments, PIs, whitespace in maps and arrays,
     * attributes in other namespaces, key and escaped-key on the input
     * element */
    { "xml-to-json(" J("array" JNS " xmlns:o=\"urn:o\" o:x=\"1\" "
      "xml:lang=\"en\"> <j:null/> <!--c--> <?p?> <j:string>a<!--c-->b"
      "<?p?>c</j:string><j:null><!--c--><?p?></j:null></j:array>") ")",
      "string:[null,\"abc\",null]" },
    { "xml-to-json(" J("array" JNS " key=\"k\" escaped-key=\"maybe\"/>")
      ")", "string:[]" },
    { "xml-to-json(parse-xml('<!--c--><j:null" JNS "/><?p?>'))",
      "string:null" },
    /* What is invalid */
    { "xml-to-json(" J("array" JNS " foo=\"1\"/>") ")", "error:FOJS0006" },
    { "xml-to-json(" J("array" JNS " j:foo=\"1\"/>") ")",
      "error:FOJS0006" },
    { "xml-to-json(" J("array" JNS "><j:null key=\"a\"/></j:array>") ")",
      "error:FOJS0006" },
    { "xml-to-json(" J("map" JNS "><j:null/></j:map>") ")",
      "error:FOJS0006" },
    { "xml-to-json(" J("map" JNS "><j:null key=\"a\" escaped-key=\"x\"/>"
      "</j:map>") ")", "error:FOJS0006" },
    { "xml-to-json(" J("string" JNS " escaped=\"maybe\">a</j:string>")
      ")", "error:FOJS0006" },
    { "xml-to-json(" J("map" JNS ">x</j:map>") ")", "error:FOJS0006" },
    { "xml-to-json(" J("array" JNS "><j:foo/></j:array>") ")",
      "error:FOJS0006" },
    { "xml-to-json(parse-xml('<array><null/></array>'))",
      "error:FOJS0006" },
    { "xml-to-json(" J("string" JNS ">ok<j:null/></j:string>") ")",
      "error:FOJS0006" },
    { "xml-to-json(" J("null" JNS "><j:null/></j:null>") ")",
      "error:FOJS0006" },
    { "xml-to-json(" J("null" JNS ">x</j:null>") ")", "error:FOJS0006" },
    { "xml-to-json(" J("null" JNS "> </j:null>") ")", "error:FOJS0006" },
    { "xml-to-json(" J("map" JNS "><j:null key=\"a\"/><j:null key=\"a\"/>"
      "</j:map>") ")", "error:FOJS0006" },
    { "xml-to-json((" J("null" JNS "/>") ", " J("null" JNS "/>") "))",
      "error:XPTY0004" },
    /* The spec over Saxon (D100): another kind of node, a document node
     * with whitespace, keys equal after expanding two-character
     * escapes, and escaped on a number */
    { "xml-to-json(" J("null" JNS "><!--c--></j:null>") "/comment())",
      "error:FOJS0006" },
    { "xml-to-json(" J("null" JNS "><?p?></j:null>") "/processing-"
      "instruction())", "error:FOJS0006" },
    { "xml-to-json(" J("string" JNS ">x</j:string>") "/text())",
      "error:FOJS0006" },
    { "xml-to-json(json-to-xml('{\"a\": 1}')/*/*/@key)",
      "error:FOJS0006" },
    { "xml-to-json(parse-xml-fragment(' <j:map" JNS "/>'))",
      "error:FOJS0006" },
    { "xml-to-json(parse-xml-fragment('<j:map" JNS "/><j:map" JNS "/>'))",
      "error:FOJS0006" },
    { "xml-to-json(parse-xml-fragment(''))", "error:FOJS0006" },
    { "xml-to-json(" J("map" JNS "><j:null key=\"&#10;\"/>"
      "<j:null key=\"\\n\" escaped-key=\"true\"/></j:map>") ")",
      "error:FOJS0006" },
    { "xml-to-json(" J("map" JNS "><j:null key=\"&#9;\"/>"
      "<j:null key=\"\\t\" escaped-key=\"true\"/></j:map>") ")",
      "error:FOJS0006" },
    { "xml-to-json(" J("map" JNS "><j:null key=\"/\"/>"
      "<j:null key=\"\\/\" escaped-key=\"true\"/></j:map>") ")",
      "error:FOJS0006" },
    { "xml-to-json(" J("map" JNS "><j:null key=\"\\n\" "
      "escaped-key=\"true\"/><j:null key=\"\\u000a\" "
      "escaped-key=\"true\"/></j:map>") ")", "error:FOJS0006" },
    { "xml-to-json(" J("map" JNS "><j:null key=\"&#x1D11E;\"/>"
      "<j:null key=\"\\uD834\\uDD1E\" escaped-key=\"true\"/></j:map>") ")",
      "error:FOJS0006" },
    { "xml-to-json(" J("map" JNS "><j:null key=\"\\n\"/>"
      "<j:null key=\"\\n\" escaped-key=\"true\"/></j:map>") ")",
      "string:{\"\\\\n\":null,\"\\n\":null}" },
    { "xml-to-json(" J("number" JNS " escaped=\"true\">1</j:number>") ")",
      "error:FOJS0006" }
};

static void
testXmlToJson(void) {
    static const xp3NodeFnCase level30[] = {
        { "xml-to-json(())", "error:XPST0017" }
    };

    CHECK_CASES(XP3_XPATH_31, xmlToJsonCases);
    CHECK_CASES(XP3_XPATH_30, level30);
}

/*
 * fn:parse-xml (F&O 3.1, 14.7.1) and fn:parse-xml-fragment (14.7.2)
 */

static const xp3NodeFnCase parseXmlCases[] = {
    { "parse-xml('<a x=\"1\">t<b/><!--c--><?p d?><![CDATA[<c>]]></a>')",
      "document(<a x=\"1\">t<b/><!--c--><?p d?>&lt;c&gt;</a>)" },
    { "parse-xml(())", "" },
    { "parse-xml('<?xml version=\"1.0\" encoding=\"EBCDIC-XX\"?>"
      "<a>\xC3\xA9</a>')/a/string()", "string:\xC3\xA9" },
    /* CDATA sections become text, merged with the text around them */
    { "count(parse-xml('<a>x<![CDATA[y]]>z</a>')/a/node())",
      "integer:1" },
    { "parse-xml('<a>&#13;\r\nb</a>') ! string-to-codepoints(string(.)) "
      "=> string-join(' ')", "string:13 10 98" },
    /* The internal subset: entities, attribute defaults and IDs */
    { "parse-xml('<!DOCTYPE a [<!ENTITY e \"<b>x</b>\"><!ENTITY f \"&e;y\">"
      "<!ATTLIST a d CDATA \"def\" i ID #IMPLIED>]><a i=\"k\">&f;</a>')"
      "/a ! (string(@d), string(.), count(b))",
      "string:def string:xy integer:1" },
    { "id('k', parse-xml('<!DOCTYPE a [<!ATTLIST b i ID #IMPLIED>]>"
      "<a><b i=\"k\"/></a>'))/name()", "string:b" },
    { "parse-xml('<!DOCTYPE a [<!ATTLIST a t NMTOKENS #IMPLIED>]>"
      "<a t=\"  x   y \"/>')/a/@t/string()", "string:x y" },
    { "parse-xml('<a xml:id=\"k\"/>') ! id('k', .)/name()", "string:a" },
    /* No validation */
    { "parse-xml('<!DOCTYPE a [<!ELEMENT a (#PCDATA)>]><a><b/></a>')"
      "/a/b/name()", "string:b" },
    /* Errors */
    { "parse-xml('<a>')", "error:FODC0006" },
    { "parse-xml('')", "error:FODC0006" },
    { "parse-xml('text')", "error:FODC0006" },
    { "parse-xml('<a/><b/>')", "error:FODC0006" },
    { "parse-xml('<p:a/>')", "error:FODC0006" },
    { "parse-xml('<a>&e;</a>')", "error:FODC0006" },
    { "parse-xml('<!DOCTYPE a [<!ENTITY e \"x\"]><a/>')",
      "error:FODC0006" },
    { "parse-xml(' <?xml version=\"1.0\"?><a/>')", "error:FODC0006" },
    { "parse-xml('<!DOCTYPE a [<!ENTITY a \"&b;&b;\"><!ENTITY b \"&a;\">]>"
      "<a>&a;</a>')", "error:FODC0006" },
    /* libxml2 is an XML 1.0 parser */
    { "parse-xml('<?xml version=\"1.1\"?><a>&#x1;</a>')",
      "error:FODC0006" },
    /* libxml2 skips a leading byte order mark */
    { "parse-xml(codepoints-to-string(65279) || '<a/>')/a/name()",
      "string:a" },
    /* The document: base URI, xml:base, no document URI, new each
     * call */
    { "let $d := parse-xml('<a xml:base=\"sub/\"><b/></a>') return "
      "(base-uri($d), base-uri($d/a/b), empty(document-uri($d)))",
      "anyURI:" BASE " anyURI:http://example.com/dir/sub/ boolean:true" },
    { "parse-xml('<a/>') is parse-xml('<a/>')", "boolean:false" },
    { "let $f := parse-xml#1 return $f('<a/>') is $f('<a/>')",
      "boolean:false" },
    { "generate-id(parse-xml('<a/>')) ne generate-id(parse-xml('<a/>'))",
      "boolean:true" },
    { "parse-xml('<a/>')/a instance of element(a, xs:untyped)",
      "boolean:true" }
};

static const xp3NodeFnCase fragmentCases[] = {
    { "parse-xml-fragment('')", "document()" },
    { "parse-xml-fragment(())", "" },
    { "parse-xml-fragment(' ')", "document( )" },
    { "parse-xml-fragment('x<a/>y<b>z</b>')",
      "document(x<a/>y<b>z</b>)" },
    { "parse-xml-fragment('<![CDATA[x]]><!--c--><?p?>')",
      "document(x<!--c--><?p?>)" },
    { "parse-xml-fragment('&lt;&#65;&amp;')", "document(&lt;A&amp;)" },
    { "parse-xml-fragment(codepoints-to-string(65279) || 'x') ! "
      "string-to-codepoints(string(.)) => string-join(' ')",
      "string:65279 120" },
    { "count(parse-xml-fragment('a<b/>c')/node())", "integer:3" },
    /* The text declaration: an optional version, a required encoding,
     * no standalone, nothing before it */
    { "parse-xml-fragment('<?xml encoding=\"utf-8\"?>x')", "document(x)" },
    { "parse-xml-fragment('<?xml version=\"1.0\" encoding=\"EBCDIC-XX\""
      " ?>x')", "document(x)" },
    { "parse-xml-fragment('<?xml  version = ''1.0''  encoding = "
      "''a-b.c_d''?>')", "document()" },
    { "parse-xml-fragment('<?xml version=\"1.0\"?>x')", "error:FODC0006" },
    { "parse-xml-fragment('<?xml version=\"1.0\" encoding=\"utf-8\" "
      "standalone=\"yes\"?>x')", "error:FODC0006" },
    { "parse-xml-fragment('<?xml version=\"1.1\" encoding=\"utf-8\"?>x')",
      "error:FODC0006" },
    { "parse-xml-fragment('<?xml encoding=\"1x\"?>x')", "error:FODC0006" },
    { "parse-xml-fragment('<?xml encoding=\"utf-8\" version=\"1.0\"?>x')",
      "error:FODC0006" },
    { "parse-xml-fragment(' <?xml encoding=\"utf-8\"?>x')",
      "error:FODC0006" },
    { "parse-xml-fragment('<?xml-stylesheet x?>')",
      "document(<?xml-stylesheet x?>)" },
    /* No DOCTYPE, no entity but the predefined ones */
    { "parse-xml-fragment('<!DOCTYPE a><a/>')", "error:FODC0006" },
    { "parse-xml-fragment('<!DOCTYPE a SYSTEM \"http://example.com/a.dtd\">"
      "<a/>')", "error:FODC0006" },
    { "parse-xml-fragment('&e;')", "error:FODC0006" },
    { "parse-xml-fragment('<a>')", "error:FODC0006" },
    { "parse-xml-fragment('</w><w>')", "error:FODC0006" },
    { "parse-xml-fragment('x</w><w>y')", "error:FODC0006" },
    { "parse-xml-fragment('<p:a/>')", "error:FODC0006" },
    /* The document */
    { "let $d := parse-xml-fragment('<a/>') return (base-uri($d), "
      "empty(document-uri($d)), $d is parse-xml-fragment('<a/>'))",
      "anyURI:" BASE " boolean:true boolean:false" }
};

static void
testParseXml(void) {
    static const xp3NodeFnCase level30[] = {
        { "parse-xml('<a/>')", "document(<a/>)" },
        { "parse-xml-fragment('<a/>')", "document(<a/>)" }
    };
    static const xp3NodeFnCase level20[] = {
        { "parse-xml('<a/>')", "error:XPST0017" },
        { "parse-xml-fragment('<a/>')", "error:XPST0017" }
    };

    CHECK_CASES(XP3_XPATH_31, parseXmlCases);
    CHECK_CASES(XP3_XPATH_31, fragmentCases);
    CHECK_CASES(XP3_XPATH_30, level30);
    CHECK_CASES(XP3_XPATH_20, level20);
}

/*
 * Nothing is read outside the string (D102)
 */

/* Write a file to the current directory. Returns 0 or -1. */
static int
writeFile(const char *name, const char *content) {
    FILE *f = fopen(name, "wb");
    int ok;

    if (f == NULL)
        return(-1);
    ok = (fputs(content, f) >= 0);
    if (fclose(f) != 0)
        ok = 0;
    return(ok ? 0 : -1);
}

/* The calls of libxml2's global entity loader */
static int loaderCalls;

static xmlParserInputPtr
countingLoader(const char *url, const char *id, xmlParserCtxtPtr ctxt) {
    (void) url;
    (void) id;
    (void) ctxt;
    loaderCalls++;
    return(NULL);
}

/* References to existing files, none of which may be read: the
 * external subset, an external general entity and an external
 * parameter entity, by relative and absolute paths, which libxml2
 * would resolve against the current directory */
static const xp3NodeFnCase externalCases[] = {
    { "parse-xml('<!DOCTYPE a SYSTEM \"" EXT_DTD "\"><a/>')/a/@d/string()",
      "" },
    { "parse-xml('<!DOCTYPE a PUBLIC \"-//x//y\" \"" EXT_DTD "\" "
      "[<!ATTLIST a e CDATA \"int\">]><a/>')/a/(@d, @e) ! string()",
      "string:int" },
    { "parse-xml('<!DOCTYPE a [<!ENTITY e SYSTEM \"" EXT_ENTITY "\">]>"
      "<a>&e;</a>')", "error:FODC0006" },
    { "parse-xml('<!DOCTYPE a [<!ENTITY e SYSTEM \"" EXT_ENTITY "\">]>"
      "<a b=\"&e;\"/>')", "error:FODC0006" },
    { "parse-xml('<!DOCTYPE a [<!ENTITY % p SYSTEM \"" EXT_PARAMETER "\">"
      "%p;]><a>&pe;</a>')", "error:FODC0006" },
    { "parse-xml('<!DOCTYPE a [<!ENTITY % p SYSTEM \"" EXT_PARAMETER "\">"
      "%p;]><a/>')", "error:FODC0006" },
    /* The first declaration binds, also an external one */
    { "parse-xml('<!DOCTYPE a [<!ENTITY e SYSTEM \"" EXT_ENTITY "\">"
      "<!ENTITY e \"int\">]><a>&e;</a>')", "error:FODC0006" },
    { "parse-xml('<!DOCTYPE a [<!ENTITY e \"int\">"
      "<!ENTITY e SYSTEM \"" EXT_ENTITY "\">]><a>&e;</a>')/a/string()",
      "string:int" },
    { "parse-xml('<!DOCTYPE a [<!ENTITY % p \"<!ENTITY pe &#34;int&#34;>"
      "\"><!ENTITY % p SYSTEM \"" EXT_PARAMETER "\">%p;]>"
      "<a>&pe;</a>')/a/string()", "string:int" },
    /* Declared but unused external entities are harmless, unless the
     * name is declared again: libxml2 looks it up to keep the raw
     * value of the second declaration, and finds the binding one
     * external */
    { "parse-xml('<!DOCTYPE a [<!ENTITY e SYSTEM \"" EXT_ENTITY "\">"
      "<!ENTITY % p SYSTEM \"" EXT_PARAMETER "\">]><a/>')/a/name()",
      "string:a" },
    { "parse-xml('<!DOCTYPE a [<!ENTITY e SYSTEM \"" EXT_ENTITY "\">"
      "<!ENTITY e \"v\">]><a/>')", "error:FODC0006" },
    { "parse-xml('<!DOCTYPE a [<!ENTITY e SYSTEM \"" EXT_ENTITY "\" "
      "NDATA n><!ENTITY e \"v\">]><a/>')", "error:FODC0006" },
    { "parse-xml('<!DOCTYPE a [<!ENTITY % p SYSTEM \"" EXT_PARAMETER
      "\"><!ENTITY % p \"v\">]><a/>')", "error:FODC0006" },
    /* An undeclared entity, also with an external subset */
    { "parse-xml('<!DOCTYPE a SYSTEM \"" EXT_DTD "\"><a>&ext;</a>')",
      "error:FODC0006" },
    /* An undeclared entity in an attribute default, which libxml2
     * only warns about after an external subset or a parameter
     * entity reference */
    { "parse-xml('<!DOCTYPE a SYSTEM \"x\" [<!ATTLIST a b CDATA "
      "\"[&u;]\">]><a/>')/a/@b/string()", "error:FODC0006" },
    { "parse-xml('<!DOCTYPE a [<!ENTITY % p \"\">%p;<!ATTLIST a b CDATA "
      "\"[&u;]\">]><a/>')/a/@b/string()", "error:FODC0006" },
    { "parse-xml('<!DOCTYPE a SYSTEM \"x\" [<!ENTITY i \"[&u;]\">"
      "<!ATTLIST a b CDATA \"&i;\">]><a/>')/a/@b/string()",
      "error:FODC0006" },
    { "parse-xml-fragment('<a>&e;</a>')", "error:FODC0006" },
    /* After a fatal error in the XML declaration, libxml2 declares the
     * entities itself, past the handler that keeps external ones out,
     * and before 2.9.11 its own lookup would load them */
    { "parse-xml('<?xml version=\"1.0\" standalone=\"maybe\"?>"
      "<!DOCTYPE a [<!ENTITY e SYSTEM \"" EXT_ENTITY "\">]><a>&e;</a>')",
      "error:FODC0006" },
    { "parse-xml('<?xml version=\"1.0\"encoding=\"UTF-8\"?>"
      "<!DOCTYPE a [<!ENTITY e SYSTEM \"" EXT_ENTITY "\">]><a b=\"&e;\"/>')",
      "error:FODC0006" },
    { "parse-xml('<?xml version=\"1.0\" standalone=\"maybe\"?>"
      "<!DOCTYPE a [<!ENTITY % p SYSTEM \"" EXT_PARAMETER "\">%p;]>"
      "<a>&pe;</a>')", "error:FODC0006" },
    /* The same, where libxml2 falls back to its own lookup: for the
     * raw value of a second declaration, and for an entity reached
     * through an internal one in an attribute value or default */
    { "parse-xml('<?xml version=\"1.0\" standalone=\"maybe\"?>"
      "<!DOCTYPE a [<!ENTITY e SYSTEM \"" EXT_ENTITY "\">"
      "<!ENTITY e \"x\">]><a/>')", "error:FODC0006" },
    { "parse-xml('<?xml version=\"1.0\" standalone=\"maybe\"?>"
      "<!DOCTYPE a [<!ENTITY e SYSTEM \"" EXT_ENTITY "\">"
      "<!ENTITY i \"&e;\">]><a b=\"&i;\"/>')", "error:FODC0006" },
    { "parse-xml('<?xml version=\"1.0\" standalone=\"maybe\"?>"
      "<!DOCTYPE a [<!ENTITY e SYSTEM \"" EXT_ENTITY "\">"
      "<!ENTITY i \"&e;\"><!ATTLIST a b CDATA \"&i;\">]><a/>')",
      "error:FODC0006" },
    { "parse-xml('<?xml version=\"1.0\" encoding=\"no good\"?>"
      "<!DOCTYPE a [<!ENTITY e SYSTEM \"" EXT_ENTITY "\">"
      "<!ENTITY e \"x\">]><a/>')", "error:FODC0006" },
    { "parse-xml('<?xml encoding=\"UTF-8\"?>"
      "<!DOCTYPE a [<!ENTITY e SYSTEM \"" EXT_ENTITY "\">"
      "<!ENTITY e \"x\">]><a/>')", "error:FODC0006" },
    { "parse-xml('<?xml version=\"1.0\" standalone=\"yes\" x=\"1\"?>"
      "<!DOCTYPE a [<!ENTITY e SYSTEM \"" EXT_ENTITY "\">"
      "<!ENTITY e \"x\">]><a/>')", "error:FODC0006" },
    /* A refused entity inside an internal one in an attribute value,
     * where stopping the parser looped forever before 2.9.11 */
    { "parse-xml('<!DOCTYPE a [<!ENTITY i \"&u;\">]><a b=\"&i;\"/>')",
      "error:FODC0006" },
    { "parse-xml('<!DOCTYPE a [<!ENTITY u SYSTEM \"" EXT_ENTITY "\">"
      "<!ENTITY i \"&u;\">]><a b=\"&i;\"/>')", "error:FODC0006" },
    /* An external entity in an attribute default, read in the DTD */
    { "parse-xml('<!DOCTYPE a SYSTEM \"x\" [<!ENTITY e SYSTEM \""
      EXT_ENTITY "\"><!ATTLIST a b CDATA \"&e;\">]><a/>')/a/@b/string()",
      "error:FODC0006" },
    { "parse-xml('<!DOCTYPE a [<!ENTITY e SYSTEM \"" EXT_ENTITY "\">"
      "<!ATTLIST a b CDATA \"&e;\">]><a/>')", "error:FODC0006" }
};

/*
 * Each case is run with the files in place, first with libxml2's own
 * entity loader, whose loading would show in the results, then with a
 * loader that counts its calls, which must stay at none.
 */
static void
testNothingLoaded(void) {
    xmlExternalEntityLoader previous = xmlGetExternalEntityLoader();

    if ((writeFile(EXT_DTD, "<!ATTLIST a d CDATA \"fromdtd\">\n"
                   "<!ENTITY ext \"fromdtd\">\n") < 0) ||
        (writeFile(EXT_ENTITY, "FROMFILE") < 0) ||
        (writeFile(EXT_PARAMETER, "<!ENTITY pe \"fromfile\">") < 0)) {
        check(0, "files written");
        goto done;
    }
    CHECK_CASES(XP3_XPATH_31, externalCases);

    loaderCalls = 0;
    xmlSetExternalEntityLoader(countingLoader);
    CHECK_CASES(XP3_XPATH_31, externalCases);
    xmlSetExternalEntityLoader(previous);
    check(loaderCalls == 0, "the entity loader is never called");

done:
    remove(EXT_DTD);
    remove(EXT_ENTITY);
    remove(EXT_PARAMETER);
}

/*
 * Messages
 */

/* libxml2's message goes into the description of FODC0006, and
 * nothing to stderr, which the TAP harness would show */
static void
testMessages(void) {
    static const struct {
        const char *expr;
        const char *part;
    } cases[] = {
        { "parse-xml('<a>')", "fn:parse-xml: the string is not "
          "well-formed XML: " },
        { "parse-xml('<a>&e;</a>')", "must be declared: \"e\"" },
        { "parse-xml-fragment('<?xml version=\"1.0\"?>')",
          "invalid text declaration" },
        { "xml-to-json(parse-xml('<x/>'))", "an element other than map" },
        { "json-to-xml('[1]', map{'validate': true()})",
          "not schema-aware" }
    };
    xp3StaticContext *sctx = newContext(XP3_XPATH_31);
    size_t i;

    if (sctx == NULL) {
        check(0, "static context created");
        return;
    }
    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        xp3Error *err = NULL;
        xp3Expr *compiled = xp3Compile(sctx, BAD_CAST cases[i].expr, &err);
        xp3DynamicContext *ctx = xp3NewDynamicContext();
        xp3Sequence *result = NULL;
        const xmlChar *message;

        if ((compiled != NULL) && (ctx != NULL))
            result = xp3Evaluate(compiled, ctx, &err);
        message = xp3ErrorMessage(err);
        if ((result != NULL) || (message == NULL) ||
            (strstr((const char *) message, cases[i].part) == NULL))
            xp3TestFail("%s: message %s", cases[i].expr,
                        (message != NULL) ? (const char *) message : "-");
        xp3FreeSequence(result);
        xp3FreeDynamicContext(ctx);
        xp3FreeExpr(compiled);
        xp3ErrorFree(err);
    }
    xp3FreeStaticContext(sctx);
}

/*
 * Limits
 */

/* Check that an expression ends with XPDY0130 within a step limit */
static void
checkStepLimit(xp3StaticContext *sctx, uint64_t steps, const char *expr,
               const char *what) {
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3Expr *compiled = NULL;
    xp3Error *err = NULL;
    xp3Sequence *result = NULL;

    if ((sctx == NULL) || (ctx == NULL) ||
        (xp3SetMaxSteps(ctx, steps) < 0)) {
        check(0, "contexts created");
        goto done;
    }
    compiled = xp3Compile(sctx, BAD_CAST expr, &err);
    if (compiled != NULL)
        result = xp3Evaluate(compiled, ctx, &err);
    check((result == NULL) && (err != NULL) &&
          (xmlStrEqual(xp3ErrorCode(err), BAD_CAST "XPDY0130")), what);

done:
    xp3FreeSequence(result);
    xp3ErrorFree(err);
    xp3FreeExpr(compiled);
    xp3FreeDynamicContext(ctx);
}

/* libxml2's depth limit applies to parse-xml, and the evaluation's to
 * json-to-xml and xml-to-json; steps count bytes and nodes */
static void
testLimits(void) {
    static const xp3NodeFnCase cases[] = {
        { "parse-xml(string-join((1 to 300) ! '<a>') || "
          "string-join((1 to 300) ! '</a>'))", "error:FODC0006" },
        { "count(parse-xml(string-join((1 to 200) ! '<a>') || "
          "string-join((1 to 200) ! '</a>'))//a)", "integer:200" },
        { "json-to-xml(string-join((1 to 5000) ! '[') || "
          "string-join((1 to 5000) ! ']'))", "error:XPDY0130" },
        { "xml-to-json(parse-xml-fragment(string-join((1 to 200) ! "
          "'<j:array" JNS ">') || string-join((1 to 200) ! "
          "'</j:array>'))) => string-length()", "integer:400" }
    };
    xp3StaticContext *sctx = newContext(XP3_XPATH_31);

    CHECK_CASES(XP3_XPATH_31, cases);

    checkStepLimit(sctx, 500,
                   "count(parse-xml('<a>' || "
                   "string-join((1 to 1000) ! '<b/>') || '</a>')//b)",
                   "the nodes of a parsed document count as steps");

    /* 2,000 matches of 251 elements each, where matching alone takes
     * far fewer steps than the limit */
    checkStepLimit(sctx, 10000,
                   "exists(analyze-string(string-join((1 to 2000) ! 'a'), "
                   "string-join((1 to 250) ! '()') || 'a'))",
                   "each element of analyze-string counts as a step");
    checkStepLimit(sctx, 10000,
                   "exists(analyze-string(string-join((1 to 2000) ! 'a'), "
                   "string-join((1 to 250) ! '(') || 'a' || "
                   "string-join((1 to 250) ! ')')))",
                   "each nested group of analyze-string counts as a step");
    xp3FreeStaticContext(sctx);
}

/*
 * Allocation failures
 */

static const xp3NodeFnCase xp3AllocCases[] = {
    { "string(count(analyze-string('xa1yb22z' || string-join((1 to 30) ! "
      "'c3'), '((a)|b)?([0-9]+)')//*))", "string:99" },
    { "xml-to-json(json-to-xml('{\"a\": [1, 2.5e0, true, null, "
      "\"x\\u0001\\\\\"], \"a\": {\"b\": {}}, \"c\\n\": \"' || "
      "string-join((1 to 50) ! 'd') || '\"}', map{'escape': true(), "
      "'duplicates': 'use-first'}), map{'indent': true()}) => "
      "string-length() => string()",
      "string:126" },
    { "xml-to-json(json-to-xml('{\"a\":1,\"a\":2,\"b\":3}', "
      "map{'duplicates': 'use-first'}))", "string:{\"a\":1,\"b\":3}" },
    { "json-to-xml('{\"a\":1,\"a\":2}', map{'duplicates': 'reject'})",
      "error:FOJS0003" },
    { "parse-xml('<a>&e;</a>')", "error:FODC0006" },
    { "parse-xml('<a><b></a>')", "error:FODC0006" },
    { "parse-xml-fragment('<?xml version=\"1.0\"?>')", "error:FODC0006" }
};

/*
 * Parsing whose allocation failures libxml2 2.9 loses: in the parser,
 * xmlCtxtUseOptionsInternal() doesn't check its copy of the encoding,
 * and xmlSwitchInputEncodingInt() doesn't check the buffer it makes,
 * so the parse goes on as if nothing had failed. These cases run from
 * libxml2 2.13 on, as the base-uri loop of testeval.c does.
 */
#if LIBXML_VERSION >= 21300
static const xp3NodeFnCase xp3AllocParseCases[] = {
    { "string-join(parse-xml('<!DOCTYPE a [<!ENTITY e \"<b>x</b>\">"
      "<!ATTLIST a d CDATA \"def\" i ID #IMPLIED>]><a i=\"k\">&e;' || "
      "string-join((1 to 20) ! '<c x=\"1\">t</c>') || '</a>')/a ! "
      "(string(@d), string(count(*)), string(id('k', .)/@i)), ' ')",
      "string:def 21 k" },
    { "string(count(parse-xml-fragment('<?xml encoding=\"utf-8\"?>x<a/>' "
      "|| string-join((1 to 20) ! '<b>y</b>'))/node()))",
      "string:22" },
    { "xml-to-json(parse-xml('<map xmlns=\"" FN "\"><null key=\"a\"/>"
      "<null key=\"\\u0061\" escaped-key=\"true\"/></map>'))",
      "error:FOJS0006" }
};
#endif

/* Evaluate expr with the n-th allocation failing, for each n until it
 * completes; each run must fail with NO_MEMORY or give expected */
static void
checkAllocationFailures(const char *expr, const char *expected) {
    xp3StaticContext *sctx = newContext(XP3_XPATH_31);
    char actual[1024];
    int i;

    if (sctx == NULL) {
        check(0, "static context created");
        return;
    }
    sctx->noOptimize = 1;
    run(sctx, expr, actual, sizeof(actual));
    if (strcmp(actual, expected) != 0) {
        xp3TestFail("%s gave %s", expr, actual);
        goto done;
    }

    if (!xp3TestAllocInstall()) {
        xp3TestSkip("this libxml2 ignores xmlMemSetup()");
        xp3TestAllocRestore();
        goto done;
    }
    for (i = 0; i < 50000; i++) {
        xp3TestAllocFailAt(i);
        run(sctx, expr, actual, sizeof(actual));
        if (!xp3TestAllocFailed()) {
            xp3TestAllocFailAt(-1);
            check(strcmp(actual, expected) == 0,
                  "the expression completes after allocation failures");
            break;
        }
        xp3TestAllocFailAt(-1);
        /* A failure while the error of an error path is reported may
         * leave that error */
        if ((strcmp(actual, "error:NO_MEMORY") != 0) &&
            ((strncmp(expected, "error:", 6) != 0) ||
             (strcmp(actual, expected) != 0))) {
            xp3TestFail("%s: allocation failure %d gave %s", expr, i,
                        actual);
            break;
        }
    }
    check((i > 0) && (i < 50000), "allocation failure points exercised");
    xp3TestAllocRestore();

done:
    xp3FreeStaticContext(sctx);
}

static void
testAllocationFailures(void) {
    size_t i;

    for (i = 0; i < sizeof(xp3AllocCases) / sizeof(xp3AllocCases[0]); i++)
        checkAllocationFailures(xp3AllocCases[i].expr,
                                xp3AllocCases[i].expected);
#if LIBXML_VERSION >= 21300
    for (i = 0; i < sizeof(xp3AllocParseCases) /
                    sizeof(xp3AllocParseCases[0]); i++)
        checkAllocationFailures(xp3AllocParseCases[i].expr,
                                xp3AllocParseCases[i].expected);
#endif
}

int
main(void) {
    xmlInitParser();
    XP3_TEST_RUN(testAnalyzeString);
    XP3_TEST_RUN(testJsonToXml);
    XP3_TEST_RUN(testXmlToJson);
    XP3_TEST_RUN(testParseXml);
    XP3_TEST_RUN(testNothingLoaded);
    XP3_TEST_RUN(testMessages);
    XP3_TEST_RUN(testLimits);
    XP3_TEST_RUN(testAllocationFailures);
    return(xp3TestDone());
}
