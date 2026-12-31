/*
 * testenvfn.c: tests for the functions that read the environment:
 * fn:unparsed-text, fn:unparsed-text-lines, fn:unparsed-text-available,
 * fn:environment-variable, fn:available-environment-variables,
 * fn:random-number-generator, fn:collation-key and
 * fn:default-language, and xp3SetEnvironment()
 *
 * The text resolver of these tests serves resources from memory for a
 * few fixed URIs and counts its calls; it reads no file. Results are
 * compared as "type:string value" for each item, or "error:CODE". Every
 * case is evaluated optimized and without optimizing.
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
#include "private/xp3ast.h"
#include "private/xp3context.h"
#include "private/xp3static.h"
#include "testalloc.h"
#include "testtap.h"

#define HOST "http://example.com/"
#define BASE HOST "dir/index.xml"

#define CODEPOINT "http://www.w3.org/2005/xpath-functions/collation/codepoint"
#define HTML_ASCII "http://www.w3.org/2005/xpath-functions/collation/" \
                   "html-ascii-case-insensitive"
#define UCA "http://www.w3.org/2013/collation/UCA"

/* é, U+FFFD and U+1F600 in UTF-8 */
#define E_ACUTE "\xC3\xA9"
#define REPLACEMENT "\xEF\xBF\xBD"
#define GRIN "\xF0\x9F\x98\x80"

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

/* "hé" in each encoding, and texts for the lines and the errors */
static const xp3Resource xp3Resources[] = {
    RESOURCE("plain.txt", "hello world"),
    RESOURCE("utf8.txt", "h" E_ACUTE),
    RESOURCE("utf8-bom.txt", "\xEF\xBB\xBF" "h" E_ACUTE),
    RESOURCE("utf16le.txt", "h\0\xE9\0"),
    RESOURCE("utf16be.txt", "\0h\0\xE9"),
    RESOURCE("utf16le-bom.txt", "\xFF\xFEh\0\xE9\0"),
    RESOURCE("utf16be-bom.txt", "\xFE\xFF\0h\0\xE9"),
    RESOURCE("utf32le.txt", "h\0\0\0\xE9\0\0\0"),
    RESOURCE("utf32be.txt", "\0\0\0h\0\0\0\xE9"),
    RESOURCE("utf32le-bom.txt", "\xFF\xFE\0\0h\0\0\0\xE9\0\0\0"),
    RESOURCE("utf32be-bom.txt", "\0\0\xFE\xFF\0\0\0h\0\0\0\xE9"),
    RESOURCE("non-bmp-utf16le.txt", "\xFF\xFE\x3D\xD8\x00\xDE"),
    RESOURCE("latin1.txt", "h\xE9"),
    RESOURCE("ascii.txt", "abc"),
    RESOURCE("bom-only.txt", "\xEF\xBB\xBF"),
    RESOURCE("empty.txt", ""),
    /* Octets that can't be decoded */
    RESOURCE("lone-utf16le.txt", "h\0\x00\xD8"),
    RESOURCE("odd-utf16le.txt", "h\0i"),
    /* Characters XML doesn't allow */
    RESOURCE("control.txt", "a\x01" "b"),
    RESOURCE("nul.txt", "a\0b"),
    RESOURCE("fffe.txt", "a\xEF\xBF\xBE"),
    RESOURCE("control.json", "[\"a\x01" "b\"]"),
    /* Line ends */
    RESOURCE("lines-lf.txt", "a\nb\n"),
    RESOURCE("lines-crlf.txt", "a\r\nb\r\n"),
    RESOURCE("lines-cr.txt", "a\rb\r"),
    RESOURCE("lines-mixed.txt", "a\r\n\nb\r\rc"),
    RESOURCE("lines-open.txt", "a\nb"),
    RESOURCE("lines-blank.txt", "a\n\n"),
    RESOURCE("lines-one.txt", "\n"),
    RESOURCE("lines-nel-ls.txt", "a\xC2\x85" "b\xE2\x80\xA8" "c"),
    RESOURCE("a.json", "{\"a\": 1}")
};

/* What the resolver was asked, and what it does when asked */
typedef struct {
    int calls;
    int noMemory;               /* an allocation of the resolver failed */
    char last[256];             /* the last URI asked for */
    /* The environment it sets on ctx when called, if ctx isn't NULL */
    xp3DynamicContext *ctx;
    const char *const *env;
} xp3Served;

/*
 * Serves the resources of HOST by name, flip.txt as "odd" on odd calls
 * and "even" on even ones, so that a second call would show, and
 * nothing.txt with data set before refusing, which the library must
 * ignore; -1 for anything else.
 */
static int
resolveText(const xmlChar *uri, void *userData, unsigned char **data,
            size_t *size) {
    xp3Served *served = userData;
    const char *name = (const char *) uri;
    const xp3Resource *found = NULL;
    xp3Resource flip;
    size_t host = strlen(HOST);
    size_t i;

    served->calls++;
    snprintf(served->last, sizeof(served->last), "%s", name);
    if (served->ctx != NULL)
        xp3SetEnvironment(served->ctx, served->env);
    if (strncmp(name, HOST, host) != 0)
        return(-1);
    name += host;
    if (strcmp(name, "nothing.txt") == 0) {
        *data = (unsigned char *) "not the library's";
        *size = 17;
        return(-1);
    }
    if (strcmp(name, "flip.txt") == 0) {
        flip.name = name;
        flip.bytes = "even";
        if (served->calls % 2 == 1)
            flip.bytes = "odd";
        flip.size = strlen(flip.bytes);
        found = &flip;
    }
    for (i = 0; i < sizeof(xp3Resources) / sizeof(xp3Resources[0]); i++) {
        if (strcmp(name, xp3Resources[i].name) == 0)
            found = &xp3Resources[i];
    }
    if (found == NULL)
        return(-1);
    *size = found->size;
    if (found->size == 0)
        return(0);
    *data = xmlMalloc(found->size);
    if (*data == NULL) {
        served->noMemory = 1;
        return(-1);
    }
    memcpy(*data, found->bytes, found->size);
    return(0);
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
        xmlChar *value;
        char item[512];

        if (type < 0) {
            appendItem(out, size, "?");
            continue;
        }
        value = xp3SequenceStringValue(seq, i);
        if (value == NULL) {
            snprintf(out, size, "error:NO_MEMORY");
            return;
        }
        snprintf(item, sizeof(item), "%s:%s",
                 (const char *) xp3AtomicTypeName((xp3AtomicType) type),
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

/* A dynamic context with the resolver and an environment list, if env
 * isn't NULL. Returns NULL if memory ran out. */
static xp3DynamicContext *
newDynamicContext(xp3Served *served, const char *const *env) {
    xp3DynamicContext *ctx = xp3NewDynamicContext();

    if (ctx == NULL)
        return(NULL);
    if ((xp3SetTextResolver(ctx, resolveText, served) < 0) ||
        ((env != NULL) && (xp3SetEnvironment(ctx, env) < 0))) {
        xp3FreeDynamicContext(ctx);
        return(NULL);
    }
    return(ctx);
}

/* Compile and evaluate once, and describe the result or the error */
static void
run(const xp3StaticContext *sctx, xp3Served *served, const char *const *env,
    const char *expr, char *out, size_t size) {
    xp3DynamicContext *ctx = newDynamicContext(served, env);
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
} xp3EnvCase;

/* Evaluate cases optimized and without optimizing, with the resolver
 * and the environment env, and compare the results */
static void
checkCases(xp3LanguageLevel level, const char *const *env,
           const xp3EnvCase *cases, size_t count) {
    xp3StaticContext *sctx = newContext(level);
    size_t i;

    if (sctx == NULL) {
        check(0, "static context created");
        return;
    }
    for (i = 0; i < count; i++) {
        int optimize;

        for (optimize = 1; optimize >= 0; optimize--) {
            xp3Served served;
            char actual[1024];

            memset(&served, 0, sizeof(served));
            sctx->noOptimize = !optimize;
            run(sctx, &served, env, cases[i].expr, actual, sizeof(actual));
            if (strcmp(actual, cases[i].expected) != 0)
                xp3TestFail("%s%s gave %s, expected %s", cases[i].expr,
                            optimize ? "" : " (not optimized)", actual,
                            cases[i].expected);
        }
    }
    xp3FreeStaticContext(sctx);
}

#define CHECK_CASES(level, env, cases) \
    checkCases(level, env, cases, sizeof(cases) / sizeof(cases[0]))

/*
 * fn:unparsed-text and its companions
 */

/* Without an encoding argument: the byte order mark, else the first
 * octets, else UTF-8 (D104) */
static const xp3EnvCase detectedCases[] = {
    { "unparsed-text('../plain.txt')", "string:hello world" },
    { "unparsed-text('/plain.txt')", "string:hello world" },
    { "unparsed-text('" HOST "plain.txt')", "string:hello world" },
    { "unparsed-text(xs:anyURI('../plain.txt'))", "string:hello world" },
    { "unparsed-text(())", "" },
    { "unparsed-text((), 'bogus encoding')", "" },
    { "unparsed-text('../utf8.txt')", "string:h" E_ACUTE },
    { "unparsed-text('../utf8-bom.txt')", "string:h" E_ACUTE },
    { "unparsed-text('../utf16le.txt')", "string:h" E_ACUTE },
    { "unparsed-text('../utf16be.txt')", "string:h" E_ACUTE },
    { "unparsed-text('../utf16le-bom.txt')", "string:h" E_ACUTE },
    { "unparsed-text('../utf16be-bom.txt')", "string:h" E_ACUTE },
    { "unparsed-text('../utf32le.txt')", "string:h" E_ACUTE },
    { "unparsed-text('../utf32be.txt')", "string:h" E_ACUTE },
    { "unparsed-text('../utf32le-bom.txt')", "string:h" E_ACUTE },
    { "unparsed-text('../utf32be-bom.txt')", "string:h" E_ACUTE },
    { "unparsed-text('../non-bmp-utf16le.txt') => string-to-codepoints()",
      "integer:128512" },
    { "unparsed-text('../bom-only.txt')", "string:" },
    { "unparsed-text('../empty.txt')", "string:" },
    /* Octets that don't decode in the inferred encoding */
    { "unparsed-text('../latin1.txt')", "error:FOUT1190" },
    { "unparsed-text('../lone-utf16le.txt')", "error:FOUT1190" },
    { "unparsed-text('../odd-utf16le.txt')", "error:FOUT1190" },
    /* Characters XML doesn't allow, which json-doc keeps */
    { "unparsed-text('../control.txt')", "error:FOUT1190" },
    { "unparsed-text('../fffe.txt')", "error:FOUT1190" },
    { "unparsed-text('../control.json')", "error:FOUT1190" },
    { "json-doc('../control.json', map{'escape': true()})?1",
      "string:a\\u0001b" },
    /* No resource */
    { "unparsed-text('../nothing.txt')", "error:FOUT1170" },
    { "unparsed-text('../none.txt')", "error:FOUT1170" },
    { "unparsed-text('../plain.txt#f')", "error:FOUT1170" },
    { "unparsed-text('%gg')", "error:FOUT1170" },
    { "unparsed-text('')", "error:FOUT1170" },
    { "unparsed-text(1)", "error:XPTY0004" },
    { "unparsed-text('../plain.txt', ())", "error:XPTY0004" },
    { "unparsed-text()", "error:XPST0017" }
};

/* With an encoding argument, which wins over a byte order mark: a mark
 * of the named encoding is dropped, another is decoded as characters */
static const xp3EnvCase encodingCases[] = {
    { "unparsed-text('../utf8.txt', 'utf-8')", "string:h" E_ACUTE },
    { "unparsed-text('../utf8.txt', 'UTF-8')", "string:h" E_ACUTE },
    { "unparsed-text('../utf8-bom.txt', 'utf-8')", "string:h" E_ACUTE },
    { "unparsed-text('../utf16be.txt', 'utf-16')", "string:h" E_ACUTE },
    { "unparsed-text('../utf16le.txt', 'utf-16le')", "string:h" E_ACUTE },
    { "unparsed-text('../utf16be.txt', 'UTF-16BE')", "string:h" E_ACUTE },
    { "unparsed-text('../utf16le-bom.txt', 'utf-16')", "string:h" E_ACUTE },
    { "unparsed-text('../utf16le-bom.txt', 'utf-16le')",
      "string:h" E_ACUTE },
    { "unparsed-text('../utf16be-bom.txt', 'utf-16')", "string:h" E_ACUTE },
    { "unparsed-text('../utf32be.txt', 'utf-32')", "string:h" E_ACUTE },
    { "unparsed-text('../utf32le.txt', 'utf-32le')", "string:h" E_ACUTE },
    { "unparsed-text('../utf32le-bom.txt', 'utf-32')", "string:h" E_ACUTE },
    { "unparsed-text('../utf32be-bom.txt', 'UTF-32BE')",
      "string:h" E_ACUTE },
    { "unparsed-text('../latin1.txt', 'iso-8859-1')", "string:h" E_ACUTE },
    { "unparsed-text('../latin1.txt', 'latin1')", "string:h" E_ACUTE },
    { "unparsed-text('../latin1.txt', 'L1')", "string:h" E_ACUTE },
    { "unparsed-text('../ascii.txt', 'us-ascii')", "string:abc" },
    { "unparsed-text('../ascii.txt', 'ASCII')", "string:abc" },
    /* A mark of another encoding is read as characters */
    { "unparsed-text('../utf8-bom.txt', 'iso-8859-1') => "
      "string-to-codepoints()",
      "integer:239 integer:187 integer:191 integer:104 integer:195 "
      "integer:169" },
    { "unparsed-text('../utf16le-bom.txt', 'utf-8')", "error:FOUT1190" },
    { "unparsed-text('../utf8-bom.txt', 'utf-16') => "
      "string-to-codepoints()", "integer:61371 integer:49000 integer:50089" },
    { "unparsed-text('../utf16be-bom.txt', 'iso-8859-1')",
      "error:FOUT1190" },
    /* Octets that don't decode as named */
    { "unparsed-text('../latin1.txt', 'utf-8')", "error:FOUT1190" },
    { "unparsed-text('../latin1.txt', 'us-ascii')", "error:FOUT1190" },
    { "unparsed-text('../lone-utf16le.txt', 'utf-16le')",
      "error:FOUT1190" },
    { "unparsed-text('../utf8.txt', 'utf-32')", "error:FOUT1190" },
    { "unparsed-text('../nul.txt', 'utf-8')", "error:FOUT1190" },
    /* Names that aren't encoding names, or that aren't supported */
    { "unparsed-text('../plain.txt', '123')", "error:FOUT1190" },
    { "unparsed-text('../plain.txt', '')", "error:FOUT1190" },
    { "unparsed-text('../plain.txt', ' utf-8')", "error:FOUT1190" },
    { "unparsed-text('../plain.txt', 'windows-1252')", "error:FOUT1190" },
    /* The URI and the resource come before the name */
    { "unparsed-text('../none.txt', '123')", "error:FOUT1170" },
    { "unparsed-text('#f', 'bogus')", "error:FOUT1170" }
};

/* Lines end at CR LF, CR or LF; a line end at the end starts none */
static const xp3EnvCase linesCases[] = {
    { "unparsed-text-lines('../lines-lf.txt')", "string:a string:b" },
    { "unparsed-text-lines('../lines-crlf.txt')", "string:a string:b" },
    { "unparsed-text-lines('../lines-cr.txt')", "string:a string:b" },
    { "unparsed-text-lines('../lines-mixed.txt')",
      "string:a string: string:b string: string:c" },
    { "unparsed-text-lines('../lines-open.txt')", "string:a string:b" },
    { "unparsed-text-lines('../lines-blank.txt')", "string:a string:" },
    { "unparsed-text-lines('../lines-one.txt')", "string:" },
    { "unparsed-text-lines('../empty.txt')", "" },
    { "unparsed-text-lines('../bom-only.txt')", "" },
    { "count(unparsed-text-lines('../lines-nel-ls.txt'))", "integer:1" },
    { "unparsed-text-lines('../utf16le-bom.txt')", "string:h" E_ACUTE },
    { "unparsed-text-lines('../latin1.txt', 'latin1')", "string:h" E_ACUTE },
    { "unparsed-text-lines(())", "" },
    /* The text keeps its line ends */
    { "unparsed-text('../lines-crlf.txt') => string-to-codepoints()",
      "integer:97 integer:13 integer:10 integer:98 integer:13 integer:10" },
    /* As tokenize() splits them */
    { "deep-equal(unparsed-text-lines('../lines-mixed.txt'), "
      "tokenize(unparsed-text('../lines-mixed.txt'), '\\r\\n|\\r|\\n'))",
      "boolean:true" },
    /* Errors as for unparsed-text */
    { "unparsed-text-lines('../latin1.txt')", "error:FOUT1190" },
    { "unparsed-text-lines('../control.txt')", "error:FOUT1190" },
    { "unparsed-text-lines('../plain.txt', '123')", "error:FOUT1190" },
    { "unparsed-text-lines('../none.txt')", "error:FOUT1170" }
};

/* False wherever unparsed-text raises FOUT1170 or FOUT1190 */
static const xp3EnvCase availableCases[] = {
    { "unparsed-text-available('../plain.txt')", "boolean:true" },
    { "unparsed-text-available('../utf16be.txt', 'utf-16')",
      "boolean:true" },
    { "unparsed-text-available('../empty.txt')", "boolean:true" },
    { "unparsed-text-available(())", "boolean:false" },
    { "unparsed-text-available((), 'bogus')", "boolean:false" },
    { "unparsed-text-available('../none.txt')", "boolean:false" },
    { "unparsed-text-available('../nothing.txt')", "boolean:false" },
    { "unparsed-text-available('../plain.txt#f')", "boolean:false" },
    { "unparsed-text-available('%gg')", "boolean:false" },
    { "unparsed-text-available('')", "boolean:false" },
    { "unparsed-text-available('../plain.txt', '123')", "boolean:false" },
    { "unparsed-text-available('../plain.txt', 'windows-1252')",
      "boolean:false" },
    { "unparsed-text-available('../latin1.txt')", "boolean:false" },
    { "unparsed-text-available('../latin1.txt', 'utf-8')",
      "boolean:false" },
    { "unparsed-text-available('../latin1.txt', 'latin1')",
      "boolean:true" },
    { "unparsed-text-available('../utf16le-bom.txt', 'utf-8')",
      "boolean:false" },
    { "unparsed-text-available('../control.txt')", "boolean:false" },
    { "unparsed-text-available('../fffe.txt')", "boolean:false" },
    { "unparsed-text-available(1)", "error:XPTY0004" }
};

/* The same URI and encoding give the same text within an evaluation;
 * different encodings of one URI may differ */
static const xp3EnvCase stableCases[] = {
    { "unparsed-text('../flip.txt'), unparsed-text('../flip.txt')",
      "string:odd string:odd" },
    { "unparsed-text-available('../flip.txt'), "
      "unparsed-text-lines('../flip.txt'), "
      "unparsed-text('../flip.txt', 'utf-8')",
      "boolean:true string:odd string:odd" },
    { "unparsed-text('../latin1.txt', 'latin1') = "
      "unparsed-text('../latin1.txt', 'utf-16be')", "boolean:false" },
    { "unparsed-text-available('../latin1.txt'), "
      "unparsed-text-available('../latin1.txt', 'latin1')",
      "boolean:false boolean:true" }
};

static void
testUnparsedText(void) {
    CHECK_CASES(XP3_XPATH_31, NULL, detectedCases);
    CHECK_CASES(XP3_XPATH_31, NULL, encodingCases);
    CHECK_CASES(XP3_XPATH_31, NULL, linesCases);
    CHECK_CASES(XP3_XPATH_31, NULL, availableCases);
    CHECK_CASES(XP3_XPATH_31, NULL, stableCases);
}

/* Each URI is asked for once per evaluation, by every function that
 * reads text resources together */
static void
testResolverCalls(void) {
    static const struct {
        const char *expr;
        int calls;
    } cases[] = {
        { "unparsed-text('../plain.txt'), unparsed-text('/plain.txt')", 1 },
        { "unparsed-text('../plain.txt'), "
          "unparsed-text-lines('../plain.txt'), "
          "unparsed-text-available('../plain.txt'), "
          "unparsed-text('../plain.txt', 'utf-8'), "
          "unparsed-text-available('../plain.txt', 'latin1')", 1 },
        { "json-doc('../a.json')?a, unparsed-text('../a.json'), "
          "unparsed-text-lines('../a.json')", 1 },
        { "unparsed-text('../plain.txt'), unparsed-text('../utf8.txt')", 2 },
        { "unparsed-text-available('../none.txt'), "
          "unparsed-text-available('../none.txt')", 1 },
        /* Not asked for: a fragment, an invalid URI, no URI */
        { "unparsed-text-available('../plain.txt#f')", 0 },
        { "unparsed-text-available('%gg')", 0 },
        { "unparsed-text-available(())", 0 }
    };
    xp3StaticContext *sctx = newContext(XP3_XPATH_31);
    size_t i;

    if (sctx == NULL) {
        check(0, "static context created");
        return;
    }
    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        xp3Served served;
        char actual[1024];

        memset(&served, 0, sizeof(served));
        run(sctx, &served, NULL, cases[i].expr, actual, sizeof(actual));
        if (served.calls != cases[i].calls)
            xp3TestFail("%s asked %d times, expected %d", cases[i].expr,
                        served.calls, cases[i].calls);
    }
    xp3FreeStaticContext(sctx);
}

/* The functions that read text resources are never folded */
static void
testNotFolded(void) {
    static const char *const exprs[] = {
        "unparsed-text('../plain.txt')",
        "unparsed-text-lines('../plain.txt')",
        "unparsed-text-available('../plain.txt')",
        "environment-variable('HOME')",
        "available-environment-variables()",
        "random-number-generator()?number",
        "random-number-generator(1)?number",
        "default-language()"
    };
    xp3StaticContext *sctx = newContext(XP3_XPATH_31);
    size_t i;

    if (sctx == NULL) {
        check(0, "static context created");
        return;
    }
    for (i = 0; i < sizeof(exprs) / sizeof(exprs[0]); i++) {
        xp3Expr *compiled = xp3Compile(sctx, BAD_CAST exprs[i], NULL);

        if ((compiled == NULL) ||
            (compiled->ast->root->kind == XP3_AST_CONSTANT))
            xp3TestFail("%s is folded", exprs[i]);
        xp3FreeExpr(compiled);
    }
    xp3FreeStaticContext(sctx);
}

/*
 * Environment variables
 */

static const char *const xp3Env[] = {
    "HOME=/home/x",
    "EMPTY=",
    "A=1=2",
    "HOME=again",               /* a duplicate, skipped */
    "NOEQ",                     /* no '=', skipped */
    "=C:=C:\\",                 /* a Windows drive, named "=C:" */
    "LONG=" E_ACUTE GRIN,
    NULL
};

/* Without a list there are no environment variables */
static const xp3EnvCase noEnvCases[] = {
    { "available-environment-variables()", "" },
    { "environment-variable('HOME')", "" },
    { "environment-variable(())", "error:XPTY0004" },
    { "environment-variable(1)", "error:XPTY0004" }
};

static const xp3EnvCase envCases[] = {
    { "available-environment-variables()",
      "string:HOME string:EMPTY string:A string:=C: string:LONG" },
    { "environment-variable('HOME')", "string:/home/x" },
    { "environment-variable('EMPTY')", "string:" },
    { "environment-variable('A')", "string:1=2" },
    { "environment-variable('=C:')", "string:C:\\" },
    { "environment-variable('LONG')", "string:" E_ACUTE GRIN },
    { "environment-variable('NOEQ')", "" },
    { "environment-variable('home')", "" },
    { "environment-variable('')", "" },
    { "every $n in available-environment-variables() satisfies "
      "exists(environment-variable($n))", "boolean:true" }
};

static void
testEnvironmentCases(void) {
    CHECK_CASES(XP3_XPATH_31, NULL, noEnvCases);
    CHECK_CASES(XP3_XPATH_31, xp3Env, envCases);
    CHECK_CASES(XP3_XPATH_30, xp3Env, envCases);
}

/* Evaluate expr in ctx and compare the result */
static void
checkIn(xp3DynamicContext *ctx, const char *expr, const char *expected,
        const char *what) {
    xp3StaticContext *sctx = newContext(XP3_XPATH_31);
    xp3Expr *compiled = NULL;
    char actual[1024];

    if (sctx != NULL)
        compiled = xp3Compile(sctx, BAD_CAST expr, NULL);
    if (compiled == NULL) {
        check(0, "compiled");
        xp3FreeStaticContext(sctx);
        return;
    }
    evaluate(compiled, ctx, actual, sizeof(actual));
    if (strcmp(actual, expected) != 0)
        xp3TestFail("%s: %s gave %s, expected %s", what, expr, actual,
                    expected);
    xp3FreeExpr(compiled);
    xp3FreeStaticContext(sctx);
}

/* Setting, replacing and clearing the list, and its copy */
static void
testSetEnvironment(void) {
    static const char *const other[] = { "HOME=/other", NULL };
    static const char *const badUtf8[] = { "OK=1", "BAD=\xC3(", NULL };
    static const char *const badName[] = { "\xFF=1", NULL };
    static const char *const empty[] = { NULL };
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    const char *copied[3];
    char *first;
    char *second;

    check(xp3SetEnvironment(NULL, xp3Env) == -1,
          "xp3SetEnvironment() without a context fails");
    if (ctx == NULL) {
        check(0, "dynamic context created");
        return;
    }
    check(xp3SetEnvironment(ctx, xp3Env) == 0, "a list is set");
    checkIn(ctx, "environment-variable('HOME')", "string:/home/x", "set");
    check(xp3SetEnvironment(ctx, badUtf8) == -1,
          "a value that isn't UTF-8 is refused");
    check(xp3SetEnvironment(ctx, badName) == -1,
          "a name that isn't UTF-8 is refused");
    checkIn(ctx, "environment-variable('HOME'), environment-variable('OK')",
            "string:/home/x", "the old list is kept");
    check(xp3SetEnvironment(ctx, other) == 0, "a list is replaced");
    checkIn(ctx, "available-environment-variables()", "string:HOME",
            "replaced");
    checkIn(ctx, "environment-variable('HOME')", "string:/other",
            "replaced");
    check(xp3SetEnvironment(ctx, empty) == 0, "an empty list is set");
    checkIn(ctx, "available-environment-variables()", "", "empty");
    check(xp3SetEnvironment(ctx, xp3Env) == 0, "set again");
    check(xp3SetEnvironment(ctx, NULL) == 0, "NULL clears the list");
    checkIn(ctx, "available-environment-variables()", "", "cleared");

    /* The caller's strings may go right after the call */
    first = malloc(16);
    second = malloc(16);
    if ((first == NULL) || (second == NULL)) {
        check(0, "allocated");
        goto done;
    }
    snprintf(first, 16, "X=first");
    snprintf(second, 16, "Y=second");
    copied[0] = first;
    copied[1] = second;
    copied[2] = NULL;
    check(xp3SetEnvironment(ctx, copied) == 0, "a list to copy is set");
    memset(first, 'z', 7);
    memset(second, 'z', 8);
    free(first);
    free(second);
    first = NULL;
    second = NULL;
    checkIn(ctx, "environment-variable('X'), environment-variable('Y')",
            "string:first string:second", "the strings are copied");

done:
    free(first);
    free(second);
    xp3FreeDynamicContext(ctx);
}

/* Each evaluation sees the list as it was when it started: a change
 * during an evaluation shows in the next one only */
static void
testEnvironmentSnapshot(void) {
    static const char *const before[] = { "V=before", NULL };
    static const char *const after[] = { "V=after", NULL };
    xp3StaticContext *sctx = newContext(XP3_XPATH_31);
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3Expr *compiled = NULL;
    xp3Served served;
    char actual[256];

    memset(&served, 0, sizeof(served));
    if ((sctx == NULL) || (ctx == NULL)) {
        check(0, "contexts created");
        goto done;
    }
    compiled = xp3Compile(sctx, BAD_CAST
                          "environment-variable('V'), "
                          "unparsed-text('../plain.txt') => "
                          "string-length(), "
                          "environment-variable('V'), "
                          "available-environment-variables()", NULL);
    if ((compiled == NULL) ||
        (xp3SetTextResolver(ctx, resolveText, &served) < 0) ||
        (xp3SetEnvironment(ctx, before) < 0)) {
        check(0, "compiled");
        goto done;
    }
    /* The resolver sets the other list in the middle */
    served.ctx = ctx;
    served.env = after;
    evaluate(compiled, ctx, actual, sizeof(actual));
    check(strcmp(actual, "string:before integer:11 string:before "
                 "string:V") == 0,
          "the evaluation keeps the list it started with");
    served.ctx = NULL;
    evaluate(compiled, ctx, actual, sizeof(actual));
    check(strcmp(actual, "string:after integer:11 string:after "
                 "string:V") == 0,
          "the next evaluation sees the new list");

done:
    xp3FreeExpr(compiled);
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(sctx);
}

/*
 * fn:random-number-generator
 */

static const xp3EnvCase randomCases[] = {
    /* Numbers in [0, 1) */
    { "every $g in (1 to 200) ! random-number-generator(.) satisfies "
      "$g?number ge 0 and $g?number lt 1", "boolean:true" },
    { "let $g := random-number-generator() return "
      "$g?number ge 0 and $g?number lt 1", "boolean:true" },
    /* The algorithm is fixed: the same seed gives the same numbers in
     * every run and on every platform (D106) */
    { "random-number-generator(42)?number", "double:0.4602514053590976" },
    { "random-number-generator(42)?next()?number",
      "double:0.18143183882333735" },
    { "random-number-generator(42)?permute(1 to 10)",
      "integer:2 integer:5 integer:9 integer:4 integer:6 integer:3 "
      "integer:10 integer:7 integer:8 integer:1" },
    /* Seeds are compared as map keys are */
    { "random-number-generator(1)?number eq "
      "random-number-generator(1.0)?number", "boolean:true" },
    { "random-number-generator(1)?number eq "
      "random-number-generator(1e0)?number", "boolean:true" },
    { "random-number-generator(1)?number eq "
      "random-number-generator('1')?number", "boolean:false" },
    { "random-number-generator(xs:untypedAtomic('1'))?number eq "
      "random-number-generator('1')?number", "boolean:true" },
    { "random-number-generator(1)?number eq "
      "random-number-generator(2)?number", "boolean:false" },
    { "random-number-generator(xs:date('2026-01-01'))?number eq "
      "random-number-generator(xs:date('2026-01-01'))?number",
      "boolean:true" },
    /* Without a seed, one per evaluation */
    { "random-number-generator()?number eq "
      "random-number-generator(())?number", "boolean:true" },
    { "deep-equal(random-number-generator()?permute(1 to 20), "
      "random-number-generator()?permute(1 to 20))", "boolean:true" },
    { "random-number-generator()?next()?number eq "
      "random-number-generator()?next()?number", "boolean:true" },
    /* The map, and its two anonymous functions */
    { "sort(map:keys(random-number-generator()))",
      "string:next string:number string:permute" },
    { "random-number-generator()?number instance of xs:double",
      "boolean:true" },
    { "function-name(random-number-generator()?next)", "" },
    { "function-name(random-number-generator()?permute)", "" },
    { "function-arity(random-number-generator()?next)", "integer:0" },
    { "function-arity(random-number-generator()?permute)", "integer:1" },
    { "random-number-generator()?next instance of function() as map(*)",
      "boolean:true" },
    /* The result type in full, map(xs:string, item()), which function
     * tests compare by the subtype rules */
    { "random-number-generator()?next instance of "
      "function() as map(xs:string, item())", "boolean:true" },
    { "random-number-generator()?next instance of "
      "function() as map(xs:anyAtomicType, item()*)", "boolean:true" },
    { "random-number-generator()?next instance of "
      "function() as map(xs:integer, item())", "boolean:false" },
    { "random-number-generator()?next instance of "
      "function() as map(xs:string, xs:double)", "boolean:false" },
    { "random-number-generator#0 instance of "
      "function() as map(xs:string, item())", "boolean:true" },
    { "random-number-generator#1 instance of "
      "function(xs:anyAtomicType?) as map(xs:string, item())",
      "boolean:true" },
    { "random-number-generator#0 instance of "
      "function() as map(xs:integer, item())", "boolean:false" },
    { "random-number-generator#0 instance of function() as item()",
      "boolean:true" },
    { "random-number-generator()?permute instance of "
      "function(item()*) as map(xs:string, item())", "boolean:false" },
    { "random-number-generator()?permute instance of "
      "function(item()*) as item()*", "boolean:true" },
    { "random-number-generator()?next() instance of map(xs:string, item())",
      "boolean:true" },
    /* permute keeps every item, and next gives another generator */
    { "random-number-generator(1)?permute(())", "" },
    { "random-number-generator(1)?permute('a')", "string:a" },
    { "let $p := random-number-generator(7)?permute(1 to 100) return "
      "deep-equal(sort($p), 1 to 100) and not(deep-equal($p, 1 to 100))",
      "boolean:true" },
    { "count(random-number-generator(1)?permute((map{}, [1], 'a', 1, "
      "count#1)))", "integer:5" },
    { "let $g := random-number-generator(3) return "
      "deep-equal($g?permute(1 to 20), $g?next()?permute(1 to 20))",
      "boolean:false" },
    { "let $g := random-number-generator(3) return "
      "$g?number eq $g?next()?number", "boolean:false" },
    { "random-number-generator((1, 2))", "error:XPTY0004" },
    { "random-number-generator(1)?permute(1, 2)", "error:XPTY0004" }
};

static void
testRandomNumberGenerator(void) {
    CHECK_CASES(XP3_XPATH_31, NULL, randomCases);
}

/* The same seed agrees across evaluations */
static void
testRandomAcrossEvaluations(void) {
    xp3StaticContext *sctx = newContext(XP3_XPATH_31);
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    xp3Expr *seeded = NULL;
    char first[256];
    char second[256];

    if ((sctx == NULL) || (ctx == NULL)) {
        check(0, "contexts created");
        goto done;
    }
    seeded = xp3Compile(sctx, BAD_CAST "random-number-generator('s')"
                        "?permute(1 to 30)", NULL);
    if (seeded == NULL) {
        check(0, "compiled");
        goto done;
    }
    evaluate(seeded, ctx, first, sizeof(first));
    evaluate(seeded, ctx, second, sizeof(second));
    check(strcmp(first, second) == 0, "a seed repeats");

done:
    xp3FreeExpr(seeded);
    xp3FreeDynamicContext(ctx);
    xp3FreeStaticContext(sctx);
}

/*
 * fn:collation-key and fn:default-language
 */

/* Strings whose keys must order as compare() orders them: cases, an
 * ASCII character between the cases, é, U+FFFD before a character
 * beyond the BMP */
#define KEY_STRINGS \
    "('', 'a', 'A', 'b', 'B', 'aB', 'Ab', 'z', '[', '_', '" E_ACUTE "', " \
    "'" REPLACEMENT "', '" GRIN "', 'a" GRIN "')"

#define AGREES(collation) \
    "let $c := '" collation "', $s := " KEY_STRINGS " return " \
    "every $a in $s, $b in $s satisfies compare($a, $b, $c) eq " \
    "(if (collation-key($a, $c) lt collation-key($b, $c)) then -1 " \
    "else if (collation-key($a, $c) eq collation-key($b, $c)) then 0 " \
    "else 1)"

static const xp3EnvCase collationKeyCases[] = {
    { AGREES(CODEPOINT), "boolean:true" },
    { AGREES(HTML_ASCII), "boolean:true" },
    { AGREES(UCA), "boolean:true" },
    { AGREES(UCA "?strength=primary"), "boolean:true" },
    { "collation-key('abc')", "base64Binary:YWJj" },
    { "collation-key('abc', '" CODEPOINT "')", "base64Binary:YWJj" },
    { "collation-key('ABC', '" HTML_ASCII "')", "base64Binary:YWJj" },
    { "collation-key('" E_ACUTE "')", "base64Binary:w6k=" },
    { "collation-key('" E_ACUTE "', '" HTML_ASCII "')",
      "base64Binary:w6k=" },
    { "collation-key('')", "base64Binary:" },
    { "collation-key('" REPLACEMENT "') lt collation-key('" GRIN "')",
      "boolean:true" },
    { "compare('" REPLACEMENT "', '" GRIN "')", "integer:-1" },
    { "collation-key('a', '" HTML_ASCII "') eq "
      "collation-key('A', '" HTML_ASCII "')", "boolean:true" },
    { "collation-key('[', '" HTML_ASCII "') lt "
      "collation-key('A', '" HTML_ASCII "')", "boolean:true" },
    { "collation-key('a') eq collation-key('A')", "boolean:false" },
    { "collation-key('a', 'http://example.com/none')", "error:FOCH0002" },
    { "collation-key('a', 'none')", "error:FOCH0002" },
    { "collation-key(())", "error:XPTY0004" },
    { "collation-key('a') instance of xs:base64Binary", "boolean:true" }
};

static const xp3EnvCase defaultLanguageCases[] = {
    { "default-language()", "language:en" },
    { "default-language() instance of xs:language", "boolean:true" },
    { "default-language(1)", "error:XPST0017" }
};

static void
testCollationKey(void) {
    CHECK_CASES(XP3_XPATH_31, NULL, collationKeyCases);
}

static void
testDefaultLanguage(void) {
    CHECK_CASES(XP3_XPATH_31, NULL, defaultLanguageCases);
}

/*
 * Language levels
 */

/* None of the functions exists at 2.0 */
static const xp3EnvCase level20Cases[] = {
    { "unparsed-text('../plain.txt')", "error:XPST0017" },
    { "unparsed-text-lines('../plain.txt')", "error:XPST0017" },
    { "unparsed-text-available('../plain.txt')", "error:XPST0017" },
    { "environment-variable('HOME')", "error:XPST0017" },
    { "available-environment-variables()", "error:XPST0017" },
    { "random-number-generator()", "error:XPST0017" },
    { "collation-key('a')", "error:XPST0017" },
    { "default-language()", "error:XPST0017" }
};

/* At 3.0, the text and environment functions only */
static const xp3EnvCase level30Cases[] = {
    { "unparsed-text('../plain.txt')", "string:hello world" },
    { "unparsed-text-lines('../lines-lf.txt')", "string:a string:b" },
    { "unparsed-text-available('../plain.txt')", "boolean:true" },
    { "available-environment-variables()", "" },
    { "random-number-generator()", "error:XPST0017" },
    { "collation-key('a')", "error:XPST0017" },
    { "default-language()", "error:XPST0017" }
};

static void
testLevels(void) {
    CHECK_CASES(XP3_XPATH_20, NULL, level20Cases);
    CHECK_CASES(XP3_XPATH_30, NULL, level30Cases);
}

/*
 * Allocation failures
 */

/* The decoders, the table with several decodings of one resource, the
 * lines and the errors */
static const char xp3AllocTextExpr[] =
    "string-join(("
    "unparsed-text('../utf8-bom.txt'), "
    "unparsed-text('../utf16le-bom.txt'), "
    "unparsed-text('../utf32be.txt', 'utf-32'), "
    "unparsed-text('../latin1.txt', 'latin1'), "
    "unparsed-text('../latin1.txt', 'utf-16be') => string-length() "
    "=> string(), "
    "unparsed-text-lines('../lines-mixed.txt'), "
    "string(unparsed-text-available('../latin1.txt')), "
    "string(unparsed-text-available('../none.txt')), "
    "string(unparsed-text-available('../control.txt'))"
    "), ' ')";

static const char xp3AllocTextExpected[] =
    "string:h" E_ACUTE " h" E_ACUTE " h" E_ACUTE " h" E_ACUTE " 1 "
    "a  b  c false false false";

static const char xp3AllocEnvExpr[] =
    "string-join((available-environment-variables(), "
    "environment-variable('HOME'), environment-variable('LONG')), ' ')";

static const char xp3AllocEnvExpected[] =
    "string:HOME EMPTY A =C: LONG /home/x " E_ACUTE GRIN;

static const char xp3AllocRandomExpr[] =
    "let $g := random-number-generator(42), $h := random-number-generator() "
    "return string-join(("
    "string($g?number), string($g?next()?next()?number), "
    "$g?permute(1 to 10) ! string(), "
    "string(count($h?permute(1 to 50))), "
    "string($h?number lt 1)"
    "), ' ')";

static const char xp3AllocRandomExpected[] =
    "string:0.4602514053590976 0.3690090525122699 2 5 9 4 6 3 10 7 8 1 "
    "50 true";

static const char xp3AllocKeyExpr[] =
    "string-join(("
    "string(collation-key('ab" GRIN "')), "
    "string(collation-key('ABC', '" HTML_ASCII "')), "
    "string(collation-key('x', '" UCA "?strength=primary')), "
    "default-language()), ' ')";

static const char xp3AllocKeyExpected[] =
    "string:YWLwn5iA YWJj eA== en";

/* The error paths, which give the error or NO_MEMORY */
static const xp3EnvCase xp3AllocErrorCases[] = {
    { "unparsed-text('../latin1.txt')", "error:FOUT1190" },
    { "unparsed-text('../latin1.txt', 'utf-8')", "error:FOUT1190" },
    { "unparsed-text('../plain.txt', '123')", "error:FOUT1190" },
    { "unparsed-text-lines('../control.txt')", "error:FOUT1190" },
    { "unparsed-text('../none.txt')", "error:FOUT1170" },
    { "collation-key('a', 'none')", "error:FOCH0002" }
};

/* Evaluate expr with the n-th allocation failing, for each n until it
 * completes; each run must fail with NO_MEMORY or give expected */
static void
checkAllocationFailures(const char *expr, const char *expected) {
    xp3StaticContext *sctx = newContext(XP3_XPATH_31);
    xp3Served served;
    char actual[1024];
    int i;

    if (sctx == NULL) {
        check(0, "static context created");
        return;
    }
    sctx->noOptimize = 1;
    memset(&served, 0, sizeof(served));
    run(sctx, &served, xp3Env, expr, actual, sizeof(actual));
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
        run(sctx, &served, xp3Env, expr, actual, sizeof(actual));
        if (!xp3TestAllocFailed()) {
            xp3TestAllocFailAt(-1);
            check(strcmp(actual, expected) == 0,
                  "the expression completes after allocation failures");
            break;
        }
        xp3TestAllocFailAt(-1);
        /* The resolver refuses when it can't allocate, which is
         * FOUT1170, or false from unparsed-text-available */
        if (served.noMemory && ((strcmp(actual, "error:FOUT1170") == 0) ||
                                (strcmp(actual, expected) == 0)))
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

/* xp3SetEnvironment() keeps the old list when memory runs out */
static void
checkSetEnvironmentFailures(void) {
    static const char *const old[] = { "OLD=1", NULL };
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    int ret = -1;
    int i;

    if ((ctx == NULL) || (xp3SetEnvironment(ctx, old) < 0)) {
        check(0, "dynamic context created");
        xp3FreeDynamicContext(ctx);
        return;
    }
    if (!xp3TestAllocInstall()) {
        xp3TestSkip("this libxml2 ignores xmlMemSetup()");
        xp3TestAllocRestore();
        xp3FreeDynamicContext(ctx);
        return;
    }
    for (i = 0; i < 1000; i++) {
        xp3TestAllocFailAt(i);
        ret = xp3SetEnvironment(ctx, xp3Env);
        if (!xp3TestAllocFailed()) {
            xp3TestAllocFailAt(-1);
            break;
        }
        xp3TestAllocFailAt(-1);
        if (ret != -1) {
            xp3TestFail("allocation failure %d gave %d", i, ret);
            break;
        }
        checkIn(ctx, "available-environment-variables()", "string:OLD",
                "the old list is kept");
    }
    check((i > 0) && (i < 1000) && (ret == 0),
          "xp3SetEnvironment() completes after allocation failures");
    xp3TestAllocRestore();
    checkIn(ctx, "environment-variable('HOME')", "string:/home/x",
            "the new list is set");
    xp3FreeDynamicContext(ctx);
}

static void
testAllocationFailures(void) {
    size_t i;

    checkAllocationFailures(xp3AllocTextExpr, xp3AllocTextExpected);
    checkAllocationFailures(xp3AllocEnvExpr, xp3AllocEnvExpected);
    checkAllocationFailures(xp3AllocRandomExpr, xp3AllocRandomExpected);
    checkAllocationFailures(xp3AllocKeyExpr, xp3AllocKeyExpected);
    for (i = 0; i < sizeof(xp3AllocErrorCases) /
                    sizeof(xp3AllocErrorCases[0]); i++)
        checkAllocationFailures(xp3AllocErrorCases[i].expr,
                                xp3AllocErrorCases[i].expected);
    checkSetEnvironmentFailures();
}

int
main(void) {
    xmlInitParser();
    XP3_TEST_RUN(testUnparsedText);
    XP3_TEST_RUN(testResolverCalls);
    XP3_TEST_RUN(testNotFolded);
    XP3_TEST_RUN(testEnvironmentCases);
    XP3_TEST_RUN(testSetEnvironment);
    XP3_TEST_RUN(testEnvironmentSnapshot);
    XP3_TEST_RUN(testRandomNumberGenerator);
    XP3_TEST_RUN(testRandomAcrossEvaluations);
    XP3_TEST_RUN(testCollationKey);
    XP3_TEST_RUN(testDefaultLanguage);
    XP3_TEST_RUN(testLevels);
    XP3_TEST_RUN(testAllocationFailures);
    return(xp3TestDone());
}
