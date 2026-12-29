/*
 * xp3json.c: a libFuzzer target to test fn:parse-json and fn:json-doc
 *
 * The input starts with a three-byte header. The first byte selects
 * the options and the function: bit 0 sets liberal, bits 1 and 2 pick
 * duplicates (use-first, use-last, reject, or the option left out),
 * bit 3 sets escape, bit 4 adds a fallback function, and bit 5 reads
 * the rest through fn:json-doc, as the bytes of a text resource that
 * the decoder reads as UTF-8, UTF-16 or UTF-32, instead of passing it
 * to fn:parse-json as a string. Such a string ends at the first NUL
 * byte, and bytes that aren't UTF-8 are replaced by U+FFFD first, as
 * strings the API takes are UTF-8. The next two bytes are a
 * big-endian allocation-failure position, 0 for none. The rest is the
 * JSON text.
 *
 * Without an allocation failure, the call must give a result or one of
 * the errors it can raise: FOJS0001 for text that isn't JSON, FOJS0003
 * only with duplicates reject, FOJS0005 only for a fallback function
 * with escape, FOUT1190 only from fn:json-doc, and XPDY0130 at a limit.
 * Two invariants are checked as well, with fn:deep-equal:
 *
 * - a text that parses without liberal parses with liberal too, to the
 *   same value, as liberal only accepts more;
 * - a text that parses with duplicates reject has no key twice, so it
 *   gives the same value with use-first and use-last.
 *
 * With an allocation failure, the call is evaluated once, and the
 * failure must end in NO_MEMORY, never in a result and never in
 * silence; the resolver refuses when its own allocation fails.
 *
 * Built with -DXP3_FUZZ_DRIVER, the file gets a main() that replays
 * files given as arguments, as xp3parse.c does.
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <libxml/parser.h>
#include <libxml/xmlmemory.h>
#include <libxml/xmlstring.h>

#include <libxpath3/xpath3.h>
#include "private/xp3chars.h"
#include "private/xp3error.h"
#include "../test/testalloc.h"

#define XP3_FUZZ_MAX_SIZE 10000

/* The static base URI, and the URI of the text resource */
#define XP3_FUZZ_BASE "file:///fuzz/"
#define XP3_FUZZ_TEXT_URI XP3_FUZZ_BASE "in.json"

/* A limit that keeps each evaluation short */
#define XP3_FUZZ_OPERATIONS 200000

/* The bits of the first byte */
#define XP3_FUZZ_LIBERAL 0x01
#define XP3_FUZZ_DUPLICATES(byte) (((byte) >> 1) & 3)
#define XP3_FUZZ_ESCAPE 0x08
#define XP3_FUZZ_FALLBACK 0x10
#define XP3_FUZZ_JSON_DOC 0x20

/* The values of duplicates the second and third bits pick; the fourth
 * leaves the option out */
static const char *const xp3FuzzDuplicates[] = {
    "use-first", "use-last", "reject", NULL
};

#define XP3_FUZZ_REJECT 2

/* The options and the function of one call */
typedef struct {
    int liberal;
    int duplicates;             /* an index of xp3FuzzDuplicates */
    int escape;
    int fallback;
    int jsonDoc;
} xp3FuzzCall;

static xp3StaticContext *fuzzCtx;
static xp3Expr *fuzzDeepEqual;      /* deep-equal($a, $b) */
static const unsigned char *fuzzText; /* the resource of the resolver */
static size_t fuzzTextSize;
static int fuzzResolverFailed;      /* its allocation failed */
static int fuzzInjects;

/* The text resource of fn:json-doc, from the input */
static int
resolveText(const xmlChar *uri, void *userData, unsigned char **data,
            size_t *size) {
    (void) userData;
    if (!xmlStrEqual(uri, BAD_CAST XP3_FUZZ_TEXT_URI))
        return(-1);
    *size = fuzzTextSize;
    if (fuzzTextSize == 0)
        return(0);
    *data = xmlMalloc(fuzzTextSize);
    if (*data == NULL) {
        fuzzResolverFailed = 1;
        return(-1);
    }
    memcpy(*data, fuzzText, fuzzTextSize);
    return(0);
}

int
LLVMFuzzerInitialize(int *argc, char ***argv) {
    (void) argc;
    (void) argv;

    fuzzInjects = xp3TestAllocInstall();
    xmlInitParser();
    fuzzCtx = xp3NewStaticContext();
    if ((fuzzCtx == NULL) ||
        (xp3SetBaseURI(fuzzCtx, BAD_CAST XP3_FUZZ_BASE) < 0) ||
        (xp3DeclareVariable(fuzzCtx, NULL, BAD_CAST "t") < 0) ||
        (xp3DeclareVariable(fuzzCtx, NULL, BAD_CAST "a") < 0) ||
        (xp3DeclareVariable(fuzzCtx, NULL, BAD_CAST "b") < 0)) {
        fprintf(stderr, "xp3json: cannot create the context\n");
        exit(1);
    }
    fuzzDeepEqual = xp3Compile(fuzzCtx, BAD_CAST "deep-equal($a, $b)",
                               NULL);
    if (fuzzDeepEqual == NULL) {
        fprintf(stderr, "xp3json: cannot compile deep-equal\n");
        exit(1);
    }
    return(0);
}

/* The expression of a call, with its options in a map constructor */
static void
buildExpression(const xp3FuzzCall *fc, char *out, size_t size) {
    const char *duplicates = xp3FuzzDuplicates[fc->duplicates];
    const char *call = "parse-json($t";
    char option[64];
    const char *liberal = "false()";
    const char *escape = "false()";
    const char *fallback = "";

    if (fc->jsonDoc)
        call = "json-doc('in.json'";
    if (fc->liberal)
        liberal = "true()";
    if (fc->escape)
        escape = "true()";
    if (fc->fallback)
        fallback = ", 'fallback': function($s) { upper-case($s) }";
    option[0] = 0;
    if (duplicates != NULL)
        snprintf(option, sizeof(option), ", 'duplicates': '%s'",
                 duplicates);
    snprintf(out, size, "%s, map { 'liberal': %s, 'escape': %s%s%s })",
             call, liberal, escape, option, fallback);
}

/* A dynamic context with $t bound to the text, or NULL if memory ran
 * out. The text ends at its first NUL, its bytes that aren't UTF-8
 * replaced. */
static xp3DynamicContext *
newDynamicContext(const unsigned char *text, size_t len) {
    xp3DynamicContext *ctx = xp3NewDynamicContext();
    const unsigned char *nul = memchr(text, 0, len);
    const xmlChar *strs[1];
    xp3Sequence *value = NULL;
    xmlChar *copy;
    size_t copyLen;
    int ok;

    if (nul != NULL)
        len = (size_t) (nul - text);
    copy = xp3ReplaceInvalidUTF8(text, len, &copyLen);
    if (copy != NULL) {
        strs[0] = copy;
        value = xp3NewStringSequence(strs, 1);
    }
    ok = (ctx != NULL) && (value != NULL) &&
         (xp3BindVariable(ctx, NULL, BAD_CAST "t", value) == 0) &&
         (xp3SetTextResolver(ctx, resolveText, NULL) == 0) &&
         (xp3SetMaxSteps(ctx, XP3_FUZZ_OPERATIONS) == 0);
    xp3FreeSequence(value);
    xmlFree(copy);
    if (!ok) {
        xp3FreeDynamicContext(ctx);
        return(NULL);
    }
    return(ctx);
}

/* Compile and evaluate a call. Returns its result, or NULL with the
 * error in *err. */
static xp3Sequence *
evaluateCall(const xp3FuzzCall *fc, xp3DynamicContext *ctx,
             xp3Error **err) {
    char expr[256];
    xp3Expr *compiled;
    xp3Sequence *result;

    buildExpression(fc, expr, sizeof(expr));
    compiled = xp3Compile(fuzzCtx, BAD_CAST expr, err);
    if (compiled == NULL)
        return(NULL);
    result = xp3Evaluate(compiled, ctx, err);
    xp3FreeExpr(compiled);
    return(result);
}

/* Whether a call may raise this error */
static int
isExpectedError(const xp3FuzzCall *fc, const xp3Error *err) {
    switch (err->code) {
        case XP3_ERR_FOJS0001:
        case XP3_ERR_LIMIT:
            return(1);
        case XP3_ERR_FOJS0003:
            return(fc->duplicates == XP3_FUZZ_REJECT);
        case XP3_ERR_FOJS0005:
            return(fc->fallback && fc->escape);
        case XP3_ERR_FOUT1190:
            return(fc->jsonDoc);
        default:
            return(0);
    }
}

/*
 * Evaluate a call with other options, which must give a value
 * deep-equal to first, or stop at a limit
 */
static void
checkSameValue(const xp3FuzzCall *fc, xp3DynamicContext *ctx,
               xp3Sequence *first, const char *what) {
    xp3Error *err = NULL;
    xp3Sequence *other = evaluateCall(fc, ctx, &err);
    xp3Sequence *equal = NULL;

    if (other == NULL) {
        if (err->code != XP3_ERR_LIMIT) {
            fprintf(stderr, "xp3json: %s raises %s\n", what,
                    (const char *) xp3ErrorCode(err));
            abort();
        }
        xp3ErrorFree(err);
        return;
    }
    if ((xp3BindVariable(ctx, NULL, BAD_CAST "a", first) < 0) ||
        (xp3BindVariable(ctx, NULL, BAD_CAST "b", other) < 0)) {
        fprintf(stderr, "xp3json: out of memory\n");
        abort();
    }
    equal = xp3Evaluate(fuzzDeepEqual, ctx, &err);
    if ((equal == NULL) && (err->code != XP3_ERR_LIMIT)) {
        fprintf(stderr, "xp3json: deep-equal raises %s\n",
                (const char *) xp3ErrorCode(err));
        abort();
    }
    if ((equal != NULL) && (xp3SequenceBoolean(equal, 0) != 1)) {
        fprintf(stderr, "xp3json: %s gives another value\n", what);
        abort();
    }
    xp3FreeSequence(equal);
    xp3FreeSequence(other);
    xp3ErrorFree(err);
}

/* Evaluate the call of the input, check its outcome and the
 * invariants */
static void
checkCall(const xp3FuzzCall *fc, const unsigned char *text, size_t len) {
    xp3DynamicContext *ctx = newDynamicContext(text, len);
    xp3Error *err = NULL;
    xp3Sequence *result;
    xp3FuzzCall other;

    if (ctx == NULL) {
        fprintf(stderr, "xp3json: cannot create a dynamic context\n");
        abort();
    }
    result = evaluateCall(fc, ctx, &err);
    if ((result == NULL) && !isExpectedError(fc, err)) {
        fprintf(stderr, "xp3json: unexpected error %s: %s\n",
                (const char *) xp3ErrorCode(err),
                (const char *) xp3ErrorMessage(err));
        abort();
    }
    if (result == NULL)
        goto done;

    if (!fc->liberal) {
        other = *fc;
        other.liberal = 1;
        checkSameValue(&other, ctx, result, "liberal");
    }
    if (fc->duplicates == XP3_FUZZ_REJECT) {
        other = *fc;
        other.duplicates = 0;
        checkSameValue(&other, ctx, result, "use-first");
        other.duplicates = 1;
        checkSameValue(&other, ctx, result, "use-last");
    }

done:
    xp3FreeSequence(result);
    xp3ErrorFree(err);
    xp3FreeDynamicContext(ctx);
}

/* Evaluate with an allocation failing: NO_MEMORY or no failure at
 * all, never a hidden one */
static void
checkAllocationFailure(const xp3FuzzCall *fc, const unsigned char *text,
                       size_t len, size_t failurePos) {
    xp3DynamicContext *ctx = NULL;
    xp3Error *err = NULL;
    xp3Sequence *result = NULL;
    int setupFailed = 0;
    int failed;

    fuzzResolverFailed = 0;
    xp3TestAllocFailAt((int) failurePos - 1);
    ctx = newDynamicContext(text, len);
    if (ctx == NULL)
        setupFailed = 1;
    else
        result = evaluateCall(fc, ctx, &err);
    failed = xp3TestAllocFailed();
    xp3TestAllocFailAt(-1);

    if (failed && !setupFailed && !fuzzResolverFailed) {
        if (result != NULL) {
            fprintf(stderr, "xp3json: a result after an allocation "
                    "failure\n");
            abort();
        }
        if (err == NULL) {
            fprintf(stderr, "xp3json: allocation failure not reported\n");
            abort();
        }
        if (err->code != XP3_ERR_NO_MEMORY) {
            fprintf(stderr, "xp3json: allocation failure reported as %s\n",
                    (const char *) xp3ErrorCode(err));
            abort();
        }
    }
    xp3FreeSequence(result);
    xp3FreeDynamicContext(ctx);
    xp3ErrorFree(err);
}

int
LLVMFuzzerTestOneInput(const char *data, size_t size) {
    const unsigned char *bytes = (const unsigned char *) data;
    xp3FuzzCall fc;
    size_t failurePos;

    if ((size < 3) || (size > XP3_FUZZ_MAX_SIZE))
        return(0);
    fc.liberal = ((bytes[0] & XP3_FUZZ_LIBERAL) != 0);
    fc.duplicates = XP3_FUZZ_DUPLICATES(bytes[0]);
    fc.escape = ((bytes[0] & XP3_FUZZ_ESCAPE) != 0);
    fc.fallback = ((bytes[0] & XP3_FUZZ_FALLBACK) != 0);
    fc.jsonDoc = ((bytes[0] & XP3_FUZZ_JSON_DOC) != 0);
    failurePos = ((size_t) bytes[1] << 8) | bytes[2];
    fuzzText = bytes + 3;
    fuzzTextSize = size - 3;

    if ((failurePos > 0) && fuzzInjects)
        checkAllocationFailure(&fc, fuzzText, fuzzTextSize, failurePos);
    else
        checkCall(&fc, fuzzText, fuzzTextSize);
    return(0);
}

#ifdef XP3_FUZZ_DRIVER

/* Replay driver: runs each file through the fuzz target once */
int
main(int argc, char **argv) {
    int i;

    LLVMFuzzerInitialize(NULL, NULL);
    if (!fuzzInjects)
        printf("xp3json: this libxml2 ignores xmlMemSetup(), replaying "
               "without allocation failures\n");

    for (i = 1; i < argc; i++) {
        FILE *f = fopen(argv[i], "rb");
        char *data;
        size_t size;

        if (f == NULL) {
            fprintf(stderr, "xp3json: cannot open %s\n", argv[i]);
            return(1);
        }
        data = malloc(XP3_FUZZ_MAX_SIZE + 1);
        if (data == NULL) {
            fclose(f);
            return(1);
        }
        size = fread(data, 1, XP3_FUZZ_MAX_SIZE + 1, f);
        fclose(f);
        if (size <= XP3_FUZZ_MAX_SIZE)
            LLVMFuzzerTestOneInput(data, size);
        else
            fprintf(stderr, "xp3json: %s is too large, skipped\n", argv[i]);
        free(data);
    }

    printf("xp3json: %d inputs replayed\n", argc - 1);
    return(0);
}

#endif /* XP3_FUZZ_DRIVER */
