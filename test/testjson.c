/*
 * testjson.c: tests for fn:parse-json, fn:json-doc and the text
 * resolver
 *
 * The resolver of these tests serves resources from memory for a few
 * fixed URIs, in UTF-8, UTF-16 and UTF-32, and counts its calls; it
 * reads no file. A result is described as "type:value" for each atomic
 * value, "[...]" for an array and "{key: value, ...}" for a map, with
 * the keys sorted, "()" for a member or value that is the empty
 * sequence, or "error:CODE". Every case is evaluated optimized and
 * without optimizing.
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
#include <libxml/xmlmemory.h>

#include <libxpath3/xpath3.h>
#include "private/xp3array.h"
#include "private/xp3context.h"
#include "private/xp3func.h"
#include "private/xp3map.h"
#include "private/xp3static.h"
#include "private/xp3types.h"
#include "private/xp3value.h"
#include "testalloc.h"
#include "testtap.h"

#define HOST "http://example.com/"
#define BASE HOST "dir/index.xml"

/* Keys of a map described at most */
#define MAX_KEYS 32

static void
check(int cond, const char *what) {
    xp3TestCheck(cond, what);
}

/*
 * The resolver
 */

/* A resource: its URI below HOST and its bytes */
typedef struct {
    const char *name;
    const char *bytes;
    size_t size;
} xp3Resource;

#define RESOURCE(name, bytes) { name, bytes, sizeof(bytes) - 1 }

/* ["é€😀"] in each encoding, with and without a byte order mark */
static const xp3Resource xp3Resources[] = {
    RESOURCE("a.json", "{\"a\": [1, 2], \"b\": null}"),
    RESOURCE("utf8.json", "[\"\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80\"]"),
    RESOURCE("utf8-bom.json",
             "\xEF\xBB\xBF[\"\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80\"]"),
    RESOURCE("utf16le.json",
             "[\0\"\0\xE9\0\xAC\x20\x3D\xD8\x00\xDE\"\0]\0"),
    RESOURCE("utf16be.json",
             "\0[\0\"\0\xE9\x20\xAC\xD8\x3D\xDE\x00\0\"\0]"),
    RESOURCE("utf16le-bom.json",
             "\xFF\xFE[\0\"\0\xE9\0\xAC\x20\x3D\xD8\x00\xDE\"\0]\0"),
    RESOURCE("utf16be-bom.json",
             "\xFE\xFF\0[\0\"\0\xE9\x20\xAC\xD8\x3D\xDE\x00\0\"\0]"),
    RESOURCE("utf32le.json",
             "[\0\0\0\"\0\0\0\xE9\0\0\0\xAC\x20\0\0\x00\xF6\x01\0"
             "\"\0\0\0]\0\0\0"),
    RESOURCE("utf32be.json",
             "\0\0\0[\0\0\0\"\0\0\0\xE9\0\0\x20\xAC\0\x01\xF6\x00"
             "\0\0\0\"\0\0\0]"),
    RESOURCE("utf32le-bom.json",
             "\xFF\xFE\0\0[\0\0\0\"\0\0\0\xE9\0\0\0\xAC\x20\0\0"
             "\x00\xF6\x01\0\"\0\0\0]\0\0\0"),
    RESOURCE("utf32be-bom.json",
             "\0\0\xFE\xFF\0\0\0[\0\0\0\"\0\0\0\xE9\0\0\x20\xAC"
             "\0\x01\xF6\x00\0\0\0\"\0\0\0]"),
    /* Two byte order marks: unparsed-text drops one, parse-json the
     * other */
    RESOURCE("bom-twice.json", "\xEF\xBB\xBF\xEF\xBB\xBF[1]"),
    /* Octets that can't be decoded */
    RESOURCE("bad-utf8.json", "[\"\xC3(\"]"),
    RESOURCE("lone-utf16.json", "[\0\"\0\x00\xD8\"\0]\0"),
    RESOURCE("big-utf32.json", "\0\0\0[\0\x11\0\0\0\0\0]"),
    /* Characters XML doesn't allow, read as their escapes (17.5.2) */
    RESOURCE("control.json", "[\"a\x01" "b\"]"),
    RESOURCE("control-outside.json", "[1]\x01"),
    RESOURCE("nul.json", "[\"a\0b\"]"),
    RESOURCE("nul-outside.json", "[1]\0"),
    RESOURCE("fffe.json", "[\"\xEF\xBF\xBE\"]"),
    RESOURCE("column.json", "[\"\x01\", x]"),
    /* A backslash before one of them starts no escape */
    RESOURCE("backslash-control.json", "[\"a\\\x01" "b\"]"),
    RESOURCE("backslash-fffe.json", "[\"a\\\xEF\xBF\xBE" "b\"]"),
    RESOURCE("backslash-ffff.json", "[\"a\\\xEF\xBF\xBF" "b\"]"),
    RESOURCE("empty.json", ""),
    RESOURCE("blank.json", " \n\t"),
    RESOURCE("dup.json", "{\"k\": 1, \"k\": 2}"),
    RESOURCE("invalid.json", "{\"k\": 1,}")
};

/* What the resolver was asked */
typedef struct {
    int calls;
    int noMemory;               /* an allocation of the resolver failed */
    char last[256];             /* the last URI asked for */
} xp3Served;

/*
 * Serves the resources of HOST by name, "1" for dir/n followed by a
 * number, empty.json with data left NULL and nothing.json with data set
 * before refusing, which the library must ignore; -1 for anything else.
 */
static int
resolveText(const xmlChar *uri, void *userData, unsigned char **data,
            size_t *size) {
    xp3Served *served = userData;
    const char *name = (const char *) uri;
    size_t host = strlen(HOST);
    size_t i;

    served->calls++;
    snprintf(served->last, sizeof(served->last), "%s", name);
    if (strncmp(name, HOST, host) != 0)
        return(-1);
    name += host;
    if (strcmp(name, "nothing.json") == 0) {
        *data = (unsigned char *) "not the library's";
        *size = 17;
        return(-1);
    }
    if ((strncmp(name, "dir/n", 5) == 0) && (name[5] >= '0') &&
        (name[5] <= '9')) {
        *data = xmlMalloc(1);
        if (*data == NULL) {
            served->noMemory = 1;
            return(-1);
        }
        (*data)[0] = '1';
        *size = 1;
        return(0);
    }
    for (i = 0; i < sizeof(xp3Resources) / sizeof(xp3Resources[0]); i++) {
        const xp3Resource *res = &xp3Resources[i];

        if (strcmp(name, res->name) != 0)
            continue;
        *size = res->size;
        if (res->size == 0)
            return(0);
        *data = xmlMalloc(res->size);
        if (*data == NULL) {
            served->noMemory = 1;
            return(-1);
        }
        memcpy(*data, res->bytes, res->size);
        return(0);
    }
    return(-1);
}

/*
 * Describing results
 */

/* A buffer being written, cut where it is full */
typedef struct {
    char *out;
    size_t size;
    size_t used;
    int noMemory;               /* a string value couldn't be made */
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

static void
putValue(xp3Text *text, const xp3Value *value);

static int
compareKeys(const void *a, const void *b) {
    const xp3Atomic *const *keyA = a;
    const xp3Atomic *const *keyB = b;

    return(strcmp((const char *) (*keyA)->u.str,
                  (const char *) (*keyB)->u.str));
}

/* A map as "{key: value, ...}", the keys sorted */
static void
putMap(xp3Text *text, const xp3Map *map) {
    xp3Atomic *keys[MAX_KEYS];
    size_t count = 0;
    xp3MapIter iter;
    xp3Atomic *key;
    xp3Value *value;
    size_t i;

    xp3MapIterInit(&iter, map);
    while ((xp3MapIterNext(&iter, &key, &value) > 0) &&
           (count < MAX_KEYS))
        keys[count++] = key;
    qsort(keys, count, sizeof(keys[0]), compareKeys);
    put(text, "{");
    for (i = 0; i < count; i++) {
        xp3MapWork work = { 0, 0 };

        if (i > 0)
            put(text, ", ");
        put(text, (const char *) keys[i]->u.str);
        put(text, ": ");
        if (xp3MapGet(map, keys[i], &value, &work) <= 0) {
            text->noMemory = 1;
            continue;
        }
        putValue(text, value);
        xp3ValueUnref(value);
    }
    put(text, "}");
}

static void
putArray(xp3Text *text, const xp3Array *array) {
    size_t i;

    put(text, "[");
    for (i = 0; i < array->size; i++) {
        if (i > 0)
            put(text, ", ");
        putValue(text, array->members[i]);
    }
    put(text, "]");
}

static void
putItem(xp3Text *text, const xp3Value *value, uint64_t index) {
    xmlChar *str;
    xp3Item item;

    if (xp3ValueItemAt(value, index, &item) <= 0) {
        text->noMemory = 1;
        return;
    }
    if (item.kind == XP3_ITEM_MAP) {
        putMap(text, item.u.map);
    } else if (item.kind == XP3_ITEM_ARRAY) {
        putArray(text, item.u.array);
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

/* A member of an array or the value of an entry: "()" if empty */
static void
putValue(xp3Text *text, const xp3Value *value) {
    uint64_t count = xp3ValueCount(value);
    uint64_t i;

    if (count == 0)
        put(text, "()");
    for (i = 0; i < count; i++) {
        if (i > 0)
            put(text, " ");
        putItem(text, value, i);
    }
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

/* A dynamic context with the resolver if served isn't NULL. Returns
 * NULL if memory ran out. */
static xp3DynamicContext *
newDynamicContext(xp3Served *served) {
    xp3DynamicContext *ctx = xp3NewDynamicContext();

    if (ctx == NULL)
        return(NULL);
    if ((served != NULL) &&
        (xp3SetTextResolver(ctx, resolveText, served) < 0)) {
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
} xp3JsonCase;

/*
 * Evaluate cases optimized and without optimizing, with the resolver
 * unless withResolver is 0, and compare the results
 */
static void
checkCases(xp3LanguageLevel level, const char *base, int withResolver,
           const xp3JsonCase *cases, size_t count) {
    xp3StaticContext *sctx = newContext(level, base);
    size_t i;

    if (sctx == NULL) {
        check(0, "static context created");
        return;
    }
    for (i = 0; i < count; i++) {
        const xp3JsonCase *jc = &cases[i];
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
            run(sctx, resolver, jc->expr, actual, sizeof(actual));
            if (strcmp(actual, jc->expected) != 0)
                xp3TestFail("%s%s\n  expected: %s\n  actual:   %s",
                            jc->expr, how, jc->expected, actual);
        }
    }
    sctx->noOptimize = 0;
    xp3FreeStaticContext(sctx);
}

#define CHECK_CASES(level, base, withResolver, cases) \
    checkCases(level, base, withResolver, cases, \
               sizeof(cases) / sizeof((cases)[0]))

/*
 * fn:parse-json (F&O 3.1, 17.5.1)
 */

/* The values of RFC 7159, 3 to 7, and how they become XDM values */
static const xp3JsonCase valueCases[] = {
    { "parse-json('1')", "double:1" },
    { "parse-json('\"a\"')", "string:a" },
    { "parse-json('true')", "boolean:true" },
    { "parse-json('false')", "boolean:false" },
    { "parse-json('null')", "" },
    { "parse-json('[]')", "[]" },
    { "parse-json('{}')", "{}" },
    { "parse-json('[1, \"a\", true, null, [], {}]')",
      "[double:1, string:a, boolean:true, (), [], {}]" },
    { "parse-json('{\"a\": null, \"b\": [null], \"c\": {\"d\": 2}}')",
      "{a: (), b: [()], c: {d: double:2}}" },
    { "parse-json(' \t\r\n[ 1 , 2 ] \n')", "[double:1, double:2]" },
    { "parse-json('\"\"')", "string:" },
    { "parse-json('{\"\": 1}')", "{: double:1}" },
    /* A byte order mark at the start is ignored, nowhere else */
    { "parse-json(codepoints-to-string(65279) || '[1]')", "[double:1]" },
    { "parse-json('[1]' || codepoints-to-string(65279))",
      "error:FOJS0001" },
    { "parse-json(codepoints-to-string((65279, 65279)) || '[1]')",
      "error:FOJS0001" },
    /* Numbers are xs:double, converted as the cast converts */
    { "parse-json('[0, -0, 1.5, 1e2, 1E-2, 2.5e+3, -12]')",
      "[double:0, double:-0, double:1.5, double:100, double:0.01, "
      "double:2500, double:-12]" },
    { "parse-json('[1e400, -1e400, 1e-400]')",
      "[double:INF, double:-INF, double:0]" },
    { "parse-json('12345678901234567890')",
      "double:1.2345678901234567E19" },
    { "parse-json('0.1') eq 0.1e0", "boolean:true" },
    { "parse-json('1' || string-join((1 to 100) ! '0')) eq 1e100",
      "boolean:true" },
    /* Strings: escapes, UTF-8 and pairs of escaped surrogates */
    { "parse-json('\"\\\" \\\\ \\/ \\b\\f\\n\\r\\t\"') => "
      "string-to-codepoints()",
      "integer:34 integer:32 integer:92 integer:32 integer:47 integer:32 "
      "integer:65533 integer:65533 integer:10 integer:13 integer:9" },
    { "parse-json('\"\\u0041\\u00e9\\u20AC\\uD83D\\uDE00\"') => "
      "string-to-codepoints()",
      "integer:65 integer:233 integer:8364 integer:128512" },
    { "parse-json('\"\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80\"') => "
      "string-to-codepoints()",
      "integer:233 integer:8364 integer:128512" },
    /* Unpaired surrogates and other characters XML doesn't allow
     * become U+FFFD without escape or fallback */
    { "parse-json('\"\\uD800\\uD800\\uDC00\"') => string-to-codepoints()",
      "integer:65533 integer:65536" },
    { "parse-json('\"\\uDC00\\uD800\"') => string-to-codepoints()",
      "integer:65533 integer:65533" },
    { "parse-json('\"\\uD800x\"') => string-to-codepoints()",
      "integer:65533 integer:120" },
    { "parse-json('\"\\u0000\\u0001\\uFFFE\\uFFFF\"') => "
      "string-to-codepoints()",
      "integer:65533 integer:65533 integer:65533 integer:65533" },
    { "parse-json('\"\\u007F\\u0085\\u0009\"') => string-to-codepoints()",
      "integer:127 integer:133 integer:9" },
    /* The argument is xs:string? */
    { "parse-json(())", "" },
    { "parse-json(xs:untypedAtomic('[1]'))", "[double:1]" },
    { "parse-json(xs:anyURI('2'))", "double:2" },
    { "parse-json(1)", "error:XPTY0004" },
    { "parse-json(('1', '2'))", "error:XPTY0004" },
    { "parse-json('1', ())", "error:XPTY0004" },
    { "parse-json('1', [])", "error:XPTY0004" },
    { "parse-json()", "error:XPST0017" }
};

/* Text that doesn't match the grammar of RFC 7159 */
static const xp3JsonCase syntaxCases[] = {
    { "parse-json('')", "error:FOJS0001" },
    { "parse-json('  ')", "error:FOJS0001" },
    { "parse-json('1 2')", "error:FOJS0001" },
    { "parse-json('[1,]')", "error:FOJS0001" },
    { "parse-json('{\"a\": 1,}')", "error:FOJS0001" },
    { "parse-json('[,1]')", "error:FOJS0001" },
    { "parse-json('[1 2]')", "error:FOJS0001" },
    { "parse-json('[1')", "error:FOJS0001" },
    { "parse-json('{\"a\" 1}')", "error:FOJS0001" },
    { "parse-json('{\"a\": }')", "error:FOJS0001" },
    { "parse-json('{a: 1}')", "error:FOJS0001" },
    { "parse-json('{1: 1}')", "error:FOJS0001" },
    { "parse-json('[1]]')", "error:FOJS0001" },
    { "parse-json('\"abc')", "error:FOJS0001" },
    { "parse-json('\"a\\\"')", "error:FOJS0001" },
    { "parse-json('\"\\x\"')", "error:FOJS0001" },
    { "parse-json('\"\\u12\"')", "error:FOJS0001" },
    { "parse-json('\"\\u12G4\"')", "error:FOJS0001" },
    { "parse-json('\"a' || codepoints-to-string(9) || 'b\"')",
      "error:FOJS0001" },
    { "parse-json('\"a' || codepoints-to-string(10) || 'b\"')",
      "error:FOJS0001" },
    { "parse-json('tru')", "error:FOJS0001" },
    { "parse-json('nul')", "error:FOJS0001" },
    { "parse-json('True')", "error:FOJS0001" },
    { "parse-json('nulll')", "error:FOJS0001" },
    { "parse-json('[01]')", "error:FOJS0001" },
    { "parse-json('[-01]')", "error:FOJS0001" },
    { "parse-json('[1.]')", "error:FOJS0001" },
    { "parse-json('[.5]')", "error:FOJS0001" },
    { "parse-json('[+1]')", "error:FOJS0001" },
    { "parse-json('[-]')", "error:FOJS0001" },
    { "parse-json('[1e]')", "error:FOJS0001" },
    { "parse-json('[1e+]')", "error:FOJS0001" },
    { "parse-json('[0x10]')", "error:FOJS0001" },
    { "parse-json('[INF]')", "error:FOJS0001" },
    { "parse-json('[NaN]')", "error:FOJS0001" },
    { "parse-json('[1,' || codepoints-to-string(160) || '2]')",
      "error:FOJS0001" },
    { "parse-json('/* c */ 1')", "error:FOJS0001" },
    { "parse-json(\"'a'\")", "error:FOJS0001" }
};

/* With liberal (D95): trailing commas, unquoted keys, the lexical
 * forms of xs:double and unknown escapes; everything else is still
 * rejected */
static const xp3JsonCase liberalCases[] = {
    { "parse-json('[1,]', map{'liberal': true()})", "[double:1]" },
    { "parse-json('{\"a\": 1,}', map{'liberal': true()})",
      "{a: double:1}" },
    { "parse-json('[1, [2,], ]', map{'liberal': true()})",
      "[double:1, [double:2]]" },
    { "parse-json('{a: 1, b_2.c-d: 2}', map{'liberal': true()})",
      "{a: double:1, b_2.c-d: double:2}" },
    { "parse-json('{\xC3\xA9t\xC3\xA9: 1}', map{'liberal': true()})",
      "{\xC3\xA9t\xC3\xA9: double:1}" },
    { "parse-json('[+1, 01, .5, 1., -.5, 1.e2]', map{'liberal': true()})",
      "[double:1, double:1, double:0.5, double:1, double:-0.5, "
      "double:100]" },
    { "parse-json('\"\\x\\q\\''\"', map{'liberal': true()})",
      "string:xq'" },
    { "parse-json('[,]', map{'liberal': true()})", "error:FOJS0001" },
    { "parse-json('[1,,]', map{'liberal': true()})", "error:FOJS0001" },
    { "parse-json('{,}', map{'liberal': true()})", "error:FOJS0001" },
    { "parse-json('{true: 1}', map{'liberal': true()})", "error:FOJS0001" },
    { "parse-json('{false: 1}', map{'liberal': true()})",
      "error:FOJS0001" },
    { "parse-json('{null: 1}', map{'liberal': true()})", "error:FOJS0001" },
    { "parse-json('{truer: 1}', map{'liberal': true()})",
      "{truer: double:1}" },
    { "parse-json('{1a: 1}', map{'liberal': true()})", "error:FOJS0001" },
    { "parse-json('{a:b: 1}', map{'liberal': true()})", "error:FOJS0001" },
    { "parse-json('[INF]', map{'liberal': true()})", "error:FOJS0001" },
    { "parse-json('[NaN]', map{'liberal': true()})", "error:FOJS0001" },
    { "parse-json('[-INF]', map{'liberal': true()})", "error:FOJS0001" },
    { "parse-json('[.]', map{'liberal': true()})", "error:FOJS0001" },
    { "parse-json('[+]', map{'liberal': true()})", "error:FOJS0001" },
    { "parse-json(\"'a'\", map{'liberal': true()})", "error:FOJS0001" },
    { "parse-json('\"a' || codepoints-to-string(9) || 'b\"', "
      "map{'liberal': true()})", "error:FOJS0001" },
    { "parse-json('\"\\u12\"', map{'liberal': true()})", "error:FOJS0001" },
    { "parse-json('1 2', map{'liberal': true()})", "error:FOJS0001" }
};

/* duplicates: use-first, the default, use-last and reject, at every
 * level, comparing keys after escapes are expanded or kept and
 * characters replaced */
static const xp3JsonCase duplicatesCases[] = {
    { "parse-json('{\"a\": 1, \"a\": 2, \"b\": 3}')",
      "{a: double:1, b: double:3}" },
    { "parse-json('{\"a\": 1, \"a\": 2}', map{'duplicates': 'use-first'})",
      "{a: double:1}" },
    { "parse-json('{\"a\": 1, \"a\": 2}', map{'duplicates': 'use-last'})",
      "{a: double:2}" },
    { "parse-json('{\"a\": 1, \"a\": 2}', map{'duplicates': 'reject'})",
      "error:FOJS0003" },
    { "parse-json('{\"a\": 1, \"b\": 2}', map{'duplicates': 'reject'})",
      "{a: double:1, b: double:2}" },
    { "parse-json('[{\"a\": {\"b\": 1, \"b\": 2}}]', "
      "map{'duplicates': 'reject'})", "error:FOJS0003" },
    { "parse-json('[{\"a\": {\"b\": 1, \"b\": 2}}]', "
      "map{'duplicates': 'use-last'})", "[{a: {b: double:2}}]" },
    { "parse-json('[{\"a\": 1}, {\"a\": 2}]', map{'duplicates': 'reject'})",
      "[{a: double:1}, {a: double:2}]" },
    { "parse-json('{\"a\": 1, \"\\u0061\": 2}', "
      "map{'duplicates': 'reject'})", "error:FOJS0003" },
    { "parse-json('{\"a\": 1, a: 2}', map{'duplicates': 'reject', "
      "'liberal': true()})", "error:FOJS0003" },
    /* Two unpaired surrogates are both U+FFFD, so the same key; kept
     * as escapes or given to a fallback function, they differ */
    { "parse-json('{\"\\uD800\": 1, \"\\uDC00\": 2}', "
      "map{'duplicates': 'reject'})", "error:FOJS0003" },
    { "parse-json('{\"\\uD800\": 1, \"\\uDC00\": 2}', "
      "map{'duplicates': 'reject', 'escape': true()})",
      "{\\uD800: double:1, \\uDC00: double:2}" },
    { "parse-json('{\"\\uD800\": 1, \"\\uDC00\": 2}', "
      "map{'duplicates': 'reject', 'fallback': function($s) { $s }})",
      "{\\uD800: double:1, \\uDC00: double:2}" },
    { "map:size(parse-json('{\"\\uD800\": 1, \"\\uDC00\": 2}'))",
      "integer:1" },
    /* With escape, the backslash is escaped too, so an escaped and a
     * raw character never give the same key */
    { "parse-json('{\"\\\\n\": 1, \"\\n\": 2}', "
      "map{'duplicates': 'reject', 'escape': true()}) => map:size()",
      "integer:2" },
    { "parse-json('{\"\\\\n\": 1, \"\\n\": 2}', "
      "map{'duplicates': 'reject'}) => map:size()", "integer:2" }
};

/* escape: the special characters as escapes, in the two-character form
 * where JSON has one, else \uXXXX in upper case (D95); the escape
 * option defaults to false (D94) */
static const xp3JsonCase escapeCases[] = {
    { "parse-json('\"\\u0001\\\\\\t\\n\\/\\b\\f\\r\\u001f\\u007f\"', "
      "map{'escape': true()})",
      "string:\\u0001\\\\\\t\\n/\\b\\f\\r\\u001F\\u007F" },
    { "parse-json('\"\\u0085\\u009F\\u00A0\"', map{'escape': true()}) => "
      "string-to-codepoints()",
      "integer:92 integer:117 integer:48 integer:48 integer:56 integer:53 "
      "integer:92 integer:117 integer:48 integer:48 integer:57 integer:70 "
      "integer:160" },
    { "parse-json('\"\\uD800\\uFFFE\\uFFFF\\u0000\"', "
      "map{'escape': true()})", "string:\\uD800\\uFFFE\\uFFFF\\u0000" },
    { "parse-json('\"\\uDE00\\uD83D\"', map{'escape': true()})",
      "string:\\uDE00\\uD83D" },
    /* Characters outside the BMP are XML characters, never escaped,
     * where Saxon escapes them */
    { "parse-json('\"\xF0\x9D\x84\x9E\"', map{'escape': true()}) => "
      "string-to-codepoints()", "integer:119070" },
    { "parse-json('\"\\uD83D\\uDE00\"', map{'escape': true()}) => "
      "string-to-codepoints()", "integer:128512" },
    { "parse-json('\"\xF0\x9F\x98\x80\"', map{'escape': true()}) => "
      "string-to-codepoints()", "integer:128512" },
    { "parse-json('\"\\\"\\u0041\"', map{'escape': true()})",
      "string:\"A" },
    { "parse-json('{\"\\t\": \"\\\\\"}', map{'escape': true()})",
      "{\\t: string:\\\\}" },
    { "parse-json('\"\\t\"', map{'escape': false()}) => "
      "string-to-codepoints()", "integer:9" },
    { "parse-json('\"\\\\\"') => string-length()", "integer:1" },
    { "parse-json('\"a\\\\b\"', map{'escape': true()}) => "
      "string-length()", "integer:4" }
};

/* fallback: a function of one argument, called with the escape in six
 * characters, upper case (D95), whose result is converted to one
 * xs:string; a map or an array is a function too */
static const xp3JsonCase fallbackCases[] = {
    { "parse-json('\"a\\uD800b\"', "
      "map{'fallback': function($s) { '[' || $s || ']' }})",
      "string:a[\\uD800]b" },
    { "parse-json('\"\\ud800\\u0001\\b\\uffff\"', "
      "map{'fallback': function($s) { '[' || $s || ']' }})",
      "string:[\\uD800][\\u0001][\\u0008][\\uFFFF]" },
    { "parse-json('{\"\\u0000\": 1}', "
      "map{'fallback': function($s) { 'NUL' }})", "{NUL: double:1}" },
    { "parse-json('\"\\uD83D\\uDE00\"', "
      "map{'fallback': function($s) { 'x' }}) => string-to-codepoints()",
      "integer:128512" },
    { "parse-json('\"\\t\\u0085\"', "
      "map{'fallback': function($s) { 'x' }}) => string-to-codepoints()",
      "integer:9 integer:133" },
    { "parse-json('\"\\u0001\"', map{'fallback': upper-case#1})",
      "string:\\U0001" },
    { "parse-json('\"\\u0001\"', map{'fallback': "
      "function($s) { xs:untypedAtomic('u') }})", "string:u" },
    { "parse-json('\"\\u0001\"', map{'fallback': "
      "function($s as xs:string) as xs:string { $s }})",
      "string:\\u0001" },
    { "parse-json('\"\\u0001\"', map{'fallback': "
      "map{'\\u0001': 'm'}})", "string:m" },
    { "parse-json('\"\\u0001\"', map{'fallback': map{}})",
      "error:XPTY0004" },
    { "parse-json('\"\\u0001\"', map{'fallback': ['y']})",
      "error:XPTY0004" },
    { "parse-json('\"\\u0001\"', map{'fallback': function($s) { () }})",
      "error:XPTY0004" },
    { "parse-json('\"\\u0001\"', map{'fallback': "
      "function($s) { ('a', 'b') }})", "error:XPTY0004" },
    { "parse-json('\"\\u0001\"', map{'fallback': function($s) { 1 }})",
      "error:XPTY0004" },
    { "parse-json('\"\\u0001\"', map{'fallback': "
      "function($s as xs:integer) { 'x' }})", "error:XPTY0004" },
    { "parse-json('\"\\u0001\"', map{'fallback': "
      "function($s) { error(QName('', 'USER1'), $s) }})", "error:USER1" },
    { "parse-json('\"\\u0001\"', map{'fallback': "
      "function($s) { error() }})", "error:FOER0000" },
    /* The function is checked when the option is read, even if it is
     * never called */
    { "parse-json('1', map{'fallback': concat#2})", "error:XPTY0004" },
    { "parse-json('1', map{'fallback': true#0})", "error:XPTY0004" },
    { "parse-json('1', map{'fallback': 'x'})", "error:XPTY0004" },
    { "parse-json('1', map{'fallback': (upper-case#1, lower-case#1)})",
      "error:XPTY0004" },
    { "parse-json('1', map{'fallback': ()})", "error:XPTY0004" },
    { "parse-json('1', map{'fallback': upper-case#1})", "double:1" }
};

/* The options: found by op:same-key, others ignored, converted as the
 * function conversion rules convert, in the order of the table, and
 * then fallback with escape true is FOJS0005 */
static const xp3JsonCase optionCases[] = {
    { "parse-json('[1,]', map{'liberal': xs:untypedAtomic('true')})",
      "[double:1]" },
    { "parse-json('[1,]', map{'liberal': [true()]})", "[double:1]" },
    { "parse-json('[1,]', map{'liberal': false()})", "error:FOJS0001" },
    { "parse-json('1', map{'liberal': 'true'})", "error:XPTY0004" },
    { "parse-json('1', map{'liberal': 1})", "error:XPTY0004" },
    { "parse-json('1', map{'liberal': ()})", "error:XPTY0004" },
    { "parse-json('1', map{'liberal': (true(), true())})",
      "error:XPTY0004" },
    { "parse-json('1', map{'liberal': xs:untypedAtomic('yes')})",
      "error:FORG0001" },
    { "parse-json('1', map{'escape': 'false'})", "error:XPTY0004" },
    { "parse-json('{\"a\": 1, \"a\": 2}', "
      "map{'duplicates': xs:untypedAtomic('use-last')})", "{a: double:2}" },
    { "parse-json('{\"a\": 1, \"a\": 2}', "
      "map{'duplicates': xs:anyURI('use-last')})", "{a: double:2}" },
    { "parse-json('{\"a\": 1, \"a\": 2}', "
      "map{'duplicates': ['use-last']})", "{a: double:2}" },
    { "parse-json('1', map{'duplicates': 'USE-LAST'})", "error:FOJS0005" },
    { "parse-json('1', map{'duplicates': ' use-last '})",
      "error:FOJS0005" },
    { "parse-json('1', map{'duplicates': 'use-any'})", "error:FOJS0005" },
    { "parse-json('1', map{'duplicates': 'combine'})", "error:FOJS0005" },
    { "parse-json('1', map{'duplicates': 'retain'})", "error:FOJS0005" },
    { "parse-json('1', map{'duplicates': 1})", "error:XPTY0004" },
    { "parse-json('1', map{'duplicates': ()})", "error:XPTY0004" },
    { "parse-json('1', map{'fallback': upper-case#1, 'escape': true()})",
      "error:FOJS0005" },
    { "parse-json('1', map{'fallback': upper-case#1, 'escape': false()})",
      "double:1" },
    /* Other entries are ignored, a QName key among them */
    { "parse-json('[1,]', map{'liberal': true(), 'other': 'x', "
      "xs:QName('xs:string'): 1, 3: 4})", "[double:1]" },
    { "parse-json('[1,]', map{xs:untypedAtomic('liberal'): true()})",
      "[double:1]" },
    { "parse-json('[1,]', map{xs:anyURI('liberal'): true()})",
      "[double:1]" },
    /* Order of checks (D95): parse-json reads its options before it
     * parses, in the order of the table, and doesn't read them for the
     * empty sequence */
    { "parse-json('[', map{'liberal': 'x'})", "error:XPTY0004" },
    { "parse-json('1', map{'liberal': 'x', 'duplicates': 'x'})",
      "error:XPTY0004" },
    { "parse-json('1', map{'duplicates': 'x', 'escape': 'x'})",
      "error:FOJS0005" },
    { "parse-json('1', map{'escape': 'x', 'fallback': 'x'})",
      "error:XPTY0004" },
    { "parse-json('1', map{'escape': true(), 'fallback': 'x'})",
      "error:XPTY0004" },
    { "parse-json((), map{'liberal': 'x'})", "" },
    { "parse-json((), map{'fallback': upper-case#1, 'escape': true()})",
      "" }
};

static void
testParseJson(void) {
    CHECK_CASES(XP3_XPATH_31, NULL, 0, valueCases);
    CHECK_CASES(XP3_XPATH_31, NULL, 0, syntaxCases);
    CHECK_CASES(XP3_XPATH_31, NULL, 0, liberalCases);
    CHECK_CASES(XP3_XPATH_31, NULL, 0, duplicatesCases);
    CHECK_CASES(XP3_XPATH_31, NULL, 0, escapeCases);
    CHECK_CASES(XP3_XPATH_31, NULL, 0, fallbackCases);
    CHECK_CASES(XP3_XPATH_31, NULL, 0, optionCases);
}

/* Neither function exists before XPath 3.1 */
static const xp3JsonCase levelCases[] = {
    { "parse-json('1')", "error:XPST0017" },
    { "json-doc('a.json')", "error:XPST0017" }
};

static void
testLevels(void) {
    CHECK_CASES(XP3_XPATH_30, BASE, 1, levelCases);
    CHECK_CASES(XP3_XPATH_20, BASE, 1, levelCases);
}

/*
 * The message of FOJS0001: the line and column, in characters
 */

static void
checkMessage(const char *expr, const char *expected) {
    xp3StaticContext *sctx = newContext(XP3_XPATH_31, BASE);
    xp3Served served;
    xp3DynamicContext *ctx;
    xp3Expr *compiled = NULL;
    xp3Error *err = NULL;
    xp3Sequence *result = NULL;
    const char *message = NULL;

    memset(&served, 0, sizeof(served));
    ctx = newDynamicContext(&served);
    if ((sctx != NULL) && (ctx != NULL))
        compiled = xp3Compile(sctx, BAD_CAST expr, NULL);
    if (compiled != NULL)
        result = xp3Evaluate(compiled, ctx, &err);
    if (err != NULL)
        message = (const char *) xp3ErrorMessage(err);
    if ((message == NULL) || (strstr(message, expected) == NULL))
        xp3TestFail("%s\n  expected a message with: %s\n  actual: %s",
                    expr, expected, (message != NULL) ? message : "none");
    xp3FreeSequence(result);
    xp3ErrorFree(err);
    xp3FreeExpr(compiled);
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(sctx);
}

static void
testMessages(void) {
    checkMessage("parse-json('[1,' || codepoints-to-string(10) || "
                 "' 2,, 3]')", "line 2, column 4");
    checkMessage("parse-json('[\"\xC3\xA9\xE2\x82\xAC\", x]')",
                 "line 1, column 8");
    checkMessage("parse-json('[1')", "found the end of the text");
    /* In the resource as it is, not with escapes written out */
    checkMessage("json-doc('../column.json')", "line 1, column 7");
    checkMessage("parse-json('{\"k\": 1, \"k\": 2}', "
                 "map{'duplicates': 'reject'})", "\"k\"");
}

/*
 * fn:json-doc (F&O 3.1, 17.5.2) and the text resolver
 */

/* Without a resolver there are no text resources */
static const xp3JsonCase noResolverCases[] = {
    { "json-doc('" HOST "a.json')", "error:FOUT1170" },
    { "json-doc('a.json')", "error:FOUT1170" },
    { "json-doc(())", "" }
};

/* A resolver without a static base URI: only absolute URIs */
static const xp3JsonCase noBaseCases[] = {
    { "json-doc('" HOST "a.json')", "{a: [double:1, double:2], b: ()}" },
    { "json-doc('a.json')", "error:FOUT1170" },
    { "json-doc('')", "error:FOUT1170" },
    { "json-doc('%gg')", "error:FOUT1170" }
};

/* The encodings: UTF-8, UTF-16 and UTF-32, by the byte order mark or
 * the first octets, and the characters XML doesn't allow */
static const xp3JsonCase jsonDocCases[] = {
    { "json-doc('../a.json')?a?2", "double:2" },
    { "json-doc('/a.json')?b", "" },
    { "json-doc('" HOST "a.json')?a?1", "double:1" },
    { "json-doc(xs:anyURI('../a.json'))?a?1", "double:1" },
    { "json-doc(xs:untypedAtomic('../a.json'))?a?1", "double:1" },
    { "json-doc(())", "" },
    { "json-doc(1)", "error:XPTY0004" },
    { "json-doc()", "error:XPST0017" },
    { "json-doc('a.json')", "error:FOUT1170" },
    { "json-doc('../nothing.json')", "error:FOUT1170" },
    { "json-doc('../a.json#f')", "error:FOUT1170" },
    { "json-doc('#f')", "error:FOUT1170" },
    { "json-doc('%gg')", "error:FOUT1170" },
    { "json-doc('../utf8.json')?1 => string-to-codepoints()",
      "integer:233 integer:8364 integer:128512" },
    { "json-doc('../utf8-bom.json')?1 => string-to-codepoints()",
      "integer:233 integer:8364 integer:128512" },
    { "json-doc('../utf16le.json')?1 => string-to-codepoints()",
      "integer:233 integer:8364 integer:128512" },
    { "json-doc('../utf16be.json')?1 => string-to-codepoints()",
      "integer:233 integer:8364 integer:128512" },
    { "json-doc('../utf16le-bom.json')?1 => string-to-codepoints()",
      "integer:233 integer:8364 integer:128512" },
    { "json-doc('../utf16be-bom.json')?1 => string-to-codepoints()",
      "integer:233 integer:8364 integer:128512" },
    { "json-doc('../utf32le.json')?1 => string-to-codepoints()",
      "integer:233 integer:8364 integer:128512" },
    { "json-doc('../utf32be.json')?1 => string-to-codepoints()",
      "integer:233 integer:8364 integer:128512" },
    { "json-doc('../utf32le-bom.json')?1 => string-to-codepoints()",
      "integer:233 integer:8364 integer:128512" },
    { "json-doc('../utf32be-bom.json')?1 => string-to-codepoints()",
      "integer:233 integer:8364 integer:128512" },
    { "json-doc('../utf16le.json', map{'escape': true()})?1 => "
      "string-to-codepoints()", "integer:233 integer:8364 integer:128512" },
    { "json-doc('../bom-twice.json')", "[double:1]" },
    { "json-doc('../bad-utf8.json')", "error:FOUT1190" },
    { "json-doc('../lone-utf16.json')", "error:FOUT1190" },
    { "json-doc('../big-utf32.json')", "error:FOUT1190" },
    /* A character XML doesn't allow is read as its escape in a string
     * and is a syntax error elsewhere */
    { "json-doc('../control.json')?1 => string-to-codepoints()",
      "integer:97 integer:65533 integer:98" },
    { "json-doc('../control.json', map{'escape': true()})",
      "[string:a\\u0001b]" },
    { "json-doc('../control.json', "
      "map{'fallback': function($s) { '<' || $s || '>' }})",
      "[string:a<\\u0001>b]" },
    { "json-doc('../nul.json', map{'escape': true()})",
      "[string:a\\u0000b]" },
    { "json-doc('../fffe.json', map{'escape': true()})",
      "[string:\\uFFFE]" },
    { "json-doc('../fffe.json')?1 => string-to-codepoints()",
      "integer:65533" },
    { "json-doc('../fffe.json', "
      "map{'fallback': function($s) { '<' || $s || '>' }})",
      "[string:<\\uFFFE>]" },
    /* ... and doesn't pair with a backslash before it */
    { "json-doc('../backslash-control.json')", "error:FOJS0001" },
    { "json-doc('../backslash-control.json', map{'liberal': true()})",
      "error:FOJS0001" },
    { "json-doc('../backslash-control.json', map{'escape': true()})",
      "error:FOJS0001" },
    { "json-doc('../backslash-fffe.json')", "error:FOJS0001" },
    { "json-doc('../backslash-fffe.json', map{'liberal': true()})",
      "error:FOJS0001" },
    { "json-doc('../backslash-fffe.json', map{'escape': true()})",
      "error:FOJS0001" },
    { "json-doc('../backslash-ffff.json')", "error:FOJS0001" },
    { "json-doc('../backslash-ffff.json', map{'liberal': true()})",
      "error:FOJS0001" },
    { "json-doc('../control-outside.json')", "error:FOJS0001" },
    { "json-doc('../nul-outside.json')", "error:FOJS0001" },
    { "json-doc('../empty.json')", "error:FOJS0001" },
    { "json-doc('../blank.json')", "error:FOJS0001" },
    { "json-doc('../invalid.json')", "error:FOJS0001" },
    { "json-doc('../invalid.json', map{'liberal': true()})",
      "{k: double:1}" },
    { "json-doc('../dup.json', map{'duplicates': 'use-last'})",
      "{k: double:2}" },
    { "json-doc('../dup.json', map{'duplicates': 'reject'})",
      "error:FOJS0003" },
    /* Order of checks (D95): the resource first, then the options */
    { "json-doc('../nothing.json', map{'liberal': 'x'})",
      "error:FOUT1170" },
    { "json-doc('../bad-utf8.json', map{'liberal': 'x'})",
      "error:FOUT1190" },
    { "json-doc('../invalid.json', map{'liberal': 'x'})",
      "error:XPTY0004" },
    { "json-doc((), map{'liberal': 'x'})", "" },
    /* The same URI gives the same resource within an evaluation */
    { "json-doc('../a.json') => deep-equal(json-doc('/a.json'))",
      "boolean:true" }
};

static void
testJsonDoc(void) {
    CHECK_CASES(XP3_XPATH_31, NULL, 0, noResolverCases);
    CHECK_CASES(XP3_XPATH_31, BASE, 0, noResolverCases);
    CHECK_CASES(XP3_XPATH_31, NULL, 1, noBaseCases);
    CHECK_CASES(XP3_XPATH_31, BASE, 1, jsonDocCases);
}

/* The URI the resolver gets is absolute, resolved by libxml2, and
 * each is asked for once per evaluation */
static void
testResolverCalls(void) {
    static const struct {
        const char *expr;
        const char *uri;
        int calls;
    } cases[] = {
        { "json-doc('x.json')", HOST "dir/x.json", 1 },
        { "json-doc('../x.json')", HOST "x.json", 1 },
        { "json-doc('./y/../x.json?q')", HOST "dir/x.json?q", 1 },
        { "json-doc('urn:example:x')", "urn:example:x", 1 },
        { "for $i in 1 to 5 return json-doc('../a.json')?a?1",
          HOST "a.json", 1 },
        { "count((1 to 5) ! json-doc('n' || string(. mod 2)))",
          HOST "dir/n0", 2 },
        { "json-doc('../a.json'), json-doc('/a.json'), "
          "json-doc('" HOST "a.json')", HOST "a.json", 1 },
        { "json-doc('../a.json'), json-doc('../dup.json')",
          HOST "dup.json", 2 },
        /* Not asked for: no URI, a fragment, an invalid URI */
        { "json-doc('x.json#f')", "", 0 },
        { "json-doc('%gg')", "", 0 },
        { "json-doc(())", "", 0 }
    };
    xp3StaticContext *sctx = newContext(XP3_XPATH_31, BASE);
    size_t i;

    if (sctx == NULL) {
        check(0, "static context created");
        return;
    }
    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        xp3Served served;
        char actual[1024];

        memset(&served, 0, sizeof(served));
        run(sctx, &served, cases[i].expr, actual, sizeof(actual));
        if ((served.calls != cases[i].calls) ||
            (strcmp(served.last, cases[i].uri) != 0))
            xp3TestFail("%s asked %d times, last for %s, expected %d "
                        "times for %s", cases[i].expr, served.calls,
                        served.last, cases[i].calls, cases[i].uri);
    }
    xp3FreeStaticContext(sctx);
}

/* Each evaluation has a table of its own and asks again */
static void
testEachEvaluationAsks(void) {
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
    compiled = xp3Compile(sctx, BAD_CAST "json-doc('../a.json')?a?2",
                          NULL);
    if ((ctx == NULL) || (compiled == NULL)) {
        check(0, "compiled");
        goto done;
    }
    evaluate(compiled, ctx, actual, sizeof(actual));
    check(strcmp(actual, "double:2") == 0, "first evaluation");
    evaluate(compiled, ctx, actual, sizeof(actual));
    check(strcmp(actual, "double:2") == 0, "second evaluation");
    check(served.calls == 2, "the resolver is asked by each evaluation");

done:
    xp3FreeExpr(compiled);
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(sctx);
}

/* The table has room for XP3_MAX_TEXT_URIS URIs; a call costs
 * XP3_TEXT_RESOLVER_STEPS steps, counted before it */
static void
testTableLimits(void) {
    xp3StaticContext *sctx = newContext(XP3_XPATH_31, BASE);
    xp3DynamicContext *ctx = NULL;
    xp3Expr *compiled = NULL;
    xp3Served served;
    char expr[256];
    char actual[256];
    char expected[64];

    if (sctx == NULL) {
        check(0, "static context created");
        return;
    }
    snprintf(expr, sizeof(expr), "count((1 to %d) ! json-doc('n' || "
             "string(.)))", XP3_MAX_TEXT_URIS);
    snprintf(expected, sizeof(expected), "integer:%d", XP3_MAX_TEXT_URIS);
    memset(&served, 0, sizeof(served));
    run(sctx, &served, expr, actual, sizeof(actual));
    check(strcmp(actual, expected) == 0, "the cap is allowed");
    check(served.calls == XP3_MAX_TEXT_URIS, "every URI asked once");

    snprintf(expr, sizeof(expr), "count((0 to %d) ! json-doc('n' || "
             "string(.)))", XP3_MAX_TEXT_URIS);
    memset(&served, 0, sizeof(served));
    run(sctx, &served, expr, actual, sizeof(actual));
    check(strcmp(actual, "error:XPDY0130") == 0, "one more is XPDY0130");
    check(served.calls == XP3_MAX_TEXT_URIS, "and isn't asked for");

    memset(&served, 0, sizeof(served));
    ctx = newDynamicContext(&served);
    compiled = xp3Compile(sctx, BAD_CAST "json-doc('../a.json')?a?1", NULL);
    if ((ctx == NULL) || (compiled == NULL)) {
        check(0, "compiled");
        goto done;
    }
    xp3SetMaxSteps(ctx, XP3_TEXT_RESOLVER_STEPS / 2);
    evaluate(compiled, ctx, actual, sizeof(actual));
    check(strcmp(actual, "error:XPDY0130") == 0, "a call takes steps");
    check(served.calls == 0, "the resolver isn't called past the limit");
    xp3SetMaxSteps(ctx, XP3_TEXT_RESOLVER_STEPS * 2);
    evaluate(compiled, ctx, actual, sizeof(actual));
    check(strcmp(actual, "double:1") == 0, "within the limit");
    check(served.calls == 1, "it is called");

done:
    xp3FreeExpr(compiled);
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(sctx);
}

/* json-doc is never folded: its result depends on the resolver */
static void
testNotFolded(void) {
    xp3StaticContext *sctx = newContext(XP3_XPATH_31, BASE);
    xp3Expr *compiled;

    if (sctx == NULL) {
        check(0, "static context created");
        return;
    }
    compiled = xp3Compile(sctx, BAD_CAST "json-doc('../a.json')?a?1",
                          NULL);
    check((compiled != NULL) &&
          (compiled->ast->root->kind != XP3_AST_CONSTANT),
          "json-doc is not folded");
    xp3FreeExpr(compiled);
    xp3FreeStaticContext(sctx);
}

/* Setting the resolver to NULL again: no resources, no calls */
static void
testResolverUnset(void) {
    xp3StaticContext *sctx = newContext(XP3_XPATH_31, BASE);
    xp3DynamicContext *ctx = NULL;
    xp3Expr *compiled = NULL;
    xp3Served served;
    char actual[256];

    memset(&served, 0, sizeof(served));
    check(xp3SetTextResolver(NULL, resolveText, &served) == -1,
          "xp3SetTextResolver() without a context fails");
    if (sctx == NULL) {
        check(0, "static context created");
        return;
    }
    ctx = newDynamicContext(&served);
    compiled = xp3Compile(sctx, BAD_CAST "json-doc('../a.json')?a?1", NULL);
    if ((ctx == NULL) || (compiled == NULL)) {
        check(0, "compiled");
        goto done;
    }
    evaluate(compiled, ctx, actual, sizeof(actual));
    check(strcmp(actual, "double:1") == 0, "read while set");
    check(xp3SetTextResolver(ctx, NULL, NULL) == 0, "unset");
    evaluate(compiled, ctx, actual, sizeof(actual));
    check(strcmp(actual, "error:FOUT1170") == 0, "not after unsetting it");
    check(served.calls == 1, "nor is the resolver called");

done:
    xp3FreeExpr(compiled);
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(sctx);
}

/*
 * Limits (D97)
 */

/* A string of count copies of unit, for deep texts */
static char *
repeat(const char *before, const char *unit, size_t count,
       const char *after) {
    size_t unitLen = strlen(unit);
    size_t beforeLen = strlen(before);
    size_t afterLen = strlen(after);
    char *str = malloc(beforeLen + unitLen * count + afterLen + 1);
    char *cur;
    size_t i;

    if (str == NULL)
        return(NULL);
    memcpy(str, before, beforeLen);
    cur = str + beforeLen;
    for (i = 0; i < count; i++) {
        memcpy(cur, unit, unitLen);
        cur += unitLen;
    }
    memcpy(cur, after, afterLen + 1);
    return(str);
}

/* Evaluate parse-json($v) with $v bound to the text, and describe the
 * result or the error */
static void
runText(const char *expr, const char *text, uint64_t maxSteps, char *out,
        size_t size) {
    xp3StaticContext *sctx = xp3NewStaticContext();
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    const xmlChar *strs[1];
    xp3Sequence *value;
    xp3Expr *compiled = NULL;

    strs[0] = BAD_CAST text;
    value = xp3NewStringSequence(strs, 1);
    snprintf(out, size, "error:setup");
    if ((sctx == NULL) || (ctx == NULL) || (value == NULL) ||
        (xp3DeclareVariable(sctx, NULL, BAD_CAST "v") < 0) ||
        (xp3BindVariable(ctx, NULL, BAD_CAST "v", value) < 0))
        goto done;
    xp3SetMaxSteps(ctx, maxSteps);
    compiled = xp3Compile(sctx, BAD_CAST expr, NULL);
    if (compiled != NULL)
        evaluate(compiled, ctx, out, size);

done:
    xp3FreeExpr(compiled);
    xp3FreeSequence(value);
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(sctx);
}

static void
testLimits(void) {
    char *text;
    char actual[256];

    /* Nested a million deep: XPDY0130 at the depth limit, with no
     * recursion on the C stack */
    text = repeat("", "[", 1000000, "");
    if (text == NULL) {
        check(0, "text built");
        return;
    }
    runText("parse-json($v)", text, 0, actual, sizeof(actual));
    check(strcmp(actual, "error:XPDY0130") == 0,
          "arrays a million deep are XPDY0130");
    free(text);

    text = repeat("", "{\"a\":", 1000000, "");
    if (text == NULL) {
        check(0, "text built");
        return;
    }
    runText("parse-json($v)", text, 0, actual, sizeof(actual));
    check(strcmp(actual, "error:XPDY0130") == 0,
          "objects a million deep are XPDY0130");
    free(text);

    /* Within the limit, deeply nested values are built and freed */
    text = repeat("", "[", 1000, "1");
    if (text != NULL) {
        char *closed = repeat(text, "]", 1000, "");

        if (closed != NULL)
            runText("count(parse-json($v))", closed, 0, actual,
                    sizeof(actual));
        check((closed != NULL) && (strcmp(actual, "integer:1") == 0),
              "arrays 1000 deep are read");
        free(closed);
    }
    free(text);

    /* A large flat array stops at the step limit: a step per value */
    text = repeat("[", "1,", 100000, "1]");
    if (text == NULL) {
        check(0, "text built");
        return;
    }
    runText("array:size(parse-json($v))", text, 0, actual, sizeof(actual));
    check(strcmp(actual, "integer:100001") == 0, "a flat array is read");
    runText("array:size(parse-json($v))", text, 50000, actual,
            sizeof(actual));
    check(strcmp(actual, "error:XPDY0130") == 0,
          "and stops at the step limit");
    free(text);

    text = repeat("{", "\"k\":1,", 100000, "\"k\":1}");
    if (text == NULL) {
        check(0, "text built");
        return;
    }
    runText("map:size(parse-json($v))", text, 0, actual, sizeof(actual));
    check(strcmp(actual, "integer:1") == 0, "one key many times");
    runText("map:size(parse-json($v))", text, 50000, actual,
            sizeof(actual));
    check(strcmp(actual, "error:XPDY0130") == 0,
          "stops at the step limit too");
    free(text);
}

/*
 * The public API
 */

/* A result built from JSON read through the map and array API */
static void
testApi(void) {
    xp3StaticContext *sctx = newContext(XP3_XPATH_31, BASE);
    xp3DynamicContext *ctx = NULL;
    xp3Expr *compiled = NULL;
    xp3Sequence *result = NULL;
    xp3Sequence *key = NULL;
    xp3Sequence *list = NULL;
    xp3Sequence *member = NULL;
    const xmlChar *names[1];
    xp3Served served;
    size_t size = 0;
    double number = 0;

    memset(&served, 0, sizeof(served));
    if (sctx == NULL) {
        check(0, "static context created");
        return;
    }
    ctx = newDynamicContext(&served);
    compiled = xp3Compile(sctx, BAD_CAST "json-doc('../a.json')", NULL);
    if ((ctx == NULL) || (compiled == NULL)) {
        check(0, "compiled");
        goto done;
    }
    result = xp3Evaluate(compiled, ctx, NULL);
    check((result != NULL) && (xp3SequenceLength(result) == 1) &&
          (xp3SequenceItemKind(result, 0) == XP3_ITEM_MAP),
          "json-doc gives a map");
    check((xp3SequenceMapSize(result, 0, &size) == 0) && (size == 2),
          "with two entries");
    names[0] = BAD_CAST "a";
    key = xp3NewStringSequence(names, 1);
    if (key != NULL)
        list = xp3SequenceMapGet(result, 0, key);
    check((list != NULL) && (xp3SequenceItemKind(list, 0) == XP3_ITEM_ARRAY)
          && (xp3SequenceArraySize(list, 0, &size) == 0) && (size == 2),
          "\"a\" is an array of two members");
    if (list != NULL)
        member = xp3SequenceArrayMember(list, 0, 1);
    check((member != NULL) &&
          (xp3SequenceAtomicType(member, 0) == XP3_TYPE_DOUBLE) &&
          (xp3SequenceDouble(member, 0, &number) == 0) && (number == 2),
          "whose second member is the xs:double 2");
    xp3FreeSequence(member);
    xp3FreeSequence(list);
    xp3FreeSequence(key);
    list = NULL;
    names[0] = BAD_CAST "b";
    key = xp3NewStringSequence(names, 1);
    if (key != NULL)
        list = xp3SequenceMapGet(result, 0, key);
    check((list != NULL) && (xp3SequenceLength(list) == 0),
          "null is the empty sequence");

done:
    xp3FreeSequence(list);
    xp3FreeSequence(key);
    xp3FreeSequence(result);
    xp3FreeExpr(compiled);
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(sctx);
}

/*
 * Allocation failures
 */

/* The parser: objects and arrays that grow, strings with escapes and
 * long runs, numbers short and long, the options, a fallback function,
 * escape output and duplicates, and the error paths */
static const char xp3AllocParseExpr[] =
    "string-join(("
    "string(array:size(parse-json('[' || string-join((1 to 40) ! "
    "string(.), ',') || ']'))), "
    "string(map:size(parse-json('{' || string-join((1 to 40) ! "
    "('\"k' || string(.) || '\":[{\"x\":null}, true]'), ',') || '}'))), "
    "parse-json('\"a\\u00e9\\uD83D\\uDE00' || string-join((1 to 100) ! "
    "'b') || '\\n\"') => string-length() => string(), "
    "string(parse-json('1' || string-join((1 to 80) ! '0'))), "
    "parse-json('\"\\uD800\\t\"', map{'escape': true()}), "
    "parse-json('\"\\uD800\"', map{'fallback': function($s) { "
    "lower-case($s) }}), "
    "string(map:size(parse-json('{\"a\":1,\"a\":2,b:3,}', "
    "map{'duplicates': 'use-last', 'liberal': true()}))), "
    "string(parse-json('{\"a\":1,\"a\":2}', map{'duplicates': "
    "xs:untypedAtomic('use-first')})?a)"
    "), ' ')";

static const char xp3AllocParseExpected[] =
    "string:40 40 104 1.0E80 \\uD800\\t \\ud800 2 1";

/* The decoder, the table and json-doc: several encodings, a missing
 * and an undecodable resource, enough URIs for the table to grow, and
 * characters XML doesn't allow */
static const char xp3AllocDocExpr[] =
    "string-join(("
    "string(count((1 to 20) ! json-doc('n' || string(.)))), "
    "json-doc('../utf16le.json')?1, "
    "json-doc('../utf32be-bom.json')?1, "
    "json-doc('../utf8-bom.json')?1, "
    "json-doc('../control.json', map{'escape': true()})?1, "
    "string(json-doc('../a.json')?a?2)"
    "), ' ')";

static const char xp3AllocDocExpected[] =
    "string:20 \xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80 "
    "\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80 "
    "\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80 a\\u0001b 2";

/* The error paths, which give the error or NO_MEMORY */
static const xp3JsonCase xp3AllocErrorCases[] = {
    { "parse-json('{\"a\":1,\"a\":2}', map{'duplicates': 'reject'})",
      "error:FOJS0003" },
    { "parse-json('[[1, {\"a\": x}]]')", "error:FOJS0001" },
    { "parse-json('[[1, {\"a\": \"' || string-join((1 to 100) ! 'b') "
      "|| '\"}]]', map{'duplicates': 'x'})", "error:FOJS0005" },
    { "parse-json('[\"\\u0001\"]', map{'fallback': "
      "function($s) { error(QName('', 'USER1'), $s) }})", "error:USER1" },
    { "parse-json('[\"\\u0001\"]', map{'fallback': function($s) { 1 }})",
      "error:XPTY0004" },
    { "json-doc('../bad-utf8.json')", "error:FOUT1190" },
    { "json-doc('../none.json')", "error:FOUT1170" },
    { "json-doc('../control-outside.json')", "error:FOJS0001" }
};

/* Evaluate expr with the n-th allocation failing, for each n until it
 * completes; each run must fail with NO_MEMORY or give expected */
static void
checkAllocationFailures(const char *expr, const char *expected) {
    xp3StaticContext *sctx = newContext(XP3_XPATH_31, BASE);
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
        xp3TestFail("%s gave %s", expr, actual);
        goto done;
    }

    if (!xp3TestAllocInstall()) {
        xp3TestSkip("this libxml2 ignores xmlMemSetup()");
        xp3TestAllocRestore();
        goto done;
    }
    for (i = 0; i < 20000; i++) {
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
        /* The resolver refuses when it can't allocate */
        if (served.noMemory && (strcmp(actual, "error:FOUT1170") == 0))
            continue;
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
    check((i > 0) && (i < 20000), "allocation failure points exercised");
    xp3TestAllocRestore();

done:
    xp3FreeStaticContext(sctx);
}

static void
testAllocationFailures(void) {
    size_t i;

    checkAllocationFailures(xp3AllocParseExpr, xp3AllocParseExpected);
    checkAllocationFailures(xp3AllocDocExpr, xp3AllocDocExpected);
    for (i = 0; i < sizeof(xp3AllocErrorCases) /
                    sizeof(xp3AllocErrorCases[0]); i++)
        checkAllocationFailures(xp3AllocErrorCases[i].expr,
                                xp3AllocErrorCases[i].expected);
}

int
main(void) {
    xmlInitParser();
    XP3_TEST_RUN(testParseJson);
    XP3_TEST_RUN(testLevels);
    XP3_TEST_RUN(testMessages);
    XP3_TEST_RUN(testJsonDoc);
    XP3_TEST_RUN(testResolverCalls);
    XP3_TEST_RUN(testEachEvaluationAsks);
    XP3_TEST_RUN(testTableLimits);
    XP3_TEST_RUN(testNotFolded);
    XP3_TEST_RUN(testResolverUnset);
    XP3_TEST_RUN(testLimits);
    XP3_TEST_RUN(testApi);
    XP3_TEST_RUN(testAllocationFailures);
    return(xp3TestDone());
}
