/*
 * xp3eval.c: the dynamic context and evaluating compiled expressions
 *
 * The evaluator walks the analysed tree (doc/DESIGN.md 3 and 7.1). Every
 * expression evaluates eagerly to a sequence with one reference, or to
 * NULL with the first error recorded. Variables live in an array of
 * slots that static analysis numbered, and the focus (XPath 3.1, 2.1.2)
 * is kept in the evaluation state and saved around the expressions
 * that change it: path steps, predicates and filters.
 *
 * Evaluation covers XPath 3.1 sections 3.1 (primary expressions, with
 * static function calls, also of extension functions, named function
 * references and inline functions), 3.2 (filters and dynamic function
 * calls), 3.3 (paths), 3.4 to 3.8 (sequences and the operators), 3.9
 * (for), 3.10 (let), 3.12 (if), 3.13 (quantified expressions), 3.14
 * (types), 3.15 (simple map) and 3.16 (arrows). Function items
 * (doc/DESIGN.md 4.1 and 7.1) hold a reference to the expression whose
 * tree they point into, so they outlive the evaluation that made them.
 * Maps, arrays and the lookup operator (3.11) are values like any
 * other. Built-in functions without an implementation raise
 * UNSUPPORTED.
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <limits.h>
#include <math.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <libxml/tree.h>
#include <libxml/xmlmemory.h>
#include <libxml/xmlstring.h>

#include "private/xp3array.h"
#include "private/xp3ast.h"
#include "private/xp3compiler.h"
#include "private/xp3context.h"
#include "private/xp3decimal.h"
#include "private/xp3double.h"
#include "private/xp3eval.h"
#include "private/xp3func.h"
#include "private/xp3funcitem.h"
#include "private/xp3map.h"
#include "private/xp3nodes.h"
#include "private/xp3ops.h"
#include "private/xp3static.h"
#include "private/xp3tree.h"
#include "private/xp3types.h"

/* Room for a name in a message, longer ones are cut */
#define XP3_NAME_BUF 200

/*
 * Dynamic context
 */

/**
 * Create a dynamic context: no context item, no variables, and the
 * default limits.
 *
 * @returns the context, to be freed with xp3FreeDynamicContext(), or
 *          NULL if memory allocation failed
 */
xp3DynamicContext *
xp3NewDynamicContext(void) {
    xp3DynamicContext *ctx = xmlMalloc(sizeof(*ctx));

    if (ctx == NULL)
        return(NULL);
    memset(ctx, 0, sizeof(*ctx));
    ctx->maxSequenceLength = XP3_MAX_SEQUENCE_ITEMS;
    ctx->maxDepth = XP3_DEFAULT_MAX_DEPTH;
    return(ctx);
}

/**
 * Free a dynamic context and release the values bound in it. NULL is
 * ignored.
 *
 * @param ctx  the context
 */
void
xp3FreeDynamicContext(xp3DynamicContext *ctx) {
    int i;

    if (ctx == NULL)
        return;
    for (i = 0; i < ctx->variableCount; i++) {
        xmlFree(ctx->variables[i].uri);
        xmlFree(ctx->variables[i].localName);
        xp3ValueUnref(ctx->variables[i].value);
    }
    xmlFree(ctx->variables);
    xp3EnvironmentUnref(ctx->environment);
    xmlFree(ctx);
}

/**
 * Set the context node, which "." and relative paths start from. Any
 * libxml2 node of a run of adjacent text nodes stands for the whole
 * run (doc/DESIGN.md 4.5). The node is mapped to the XDM node it
 * stands for when each evaluation starts, so the tree may change
 * between evaluations; an evaluation fails with XPDY0002 if the node
 * then stands for none, as text whose run has lost its content.
 *
 * @param ctx   the context
 * @param node  the node, or NULL for no context item
 * @returns 0, or -1 if ctx is NULL or the node is not part of the XDM
 *          tree: a DTD, an entity reference, a namespace declaration,
 *          or text without content
 */
int
xp3SetContextNode(xp3DynamicContext *ctx, xmlNodePtr node) {
    if (ctx == NULL)
        return(-1);
    if ((node != NULL) && (xp3NodeCanonical(node) == NULL))
        return(-1);
    ctx->contextNode = node;
    return(0);
}

/**
 * Bind a value to a variable, which expressions compiled with the
 * variable declared (xp3DeclareVariable()) can use. Binding the same
 * name again replaces the value.
 *
 * @param ctx        the context
 * @param uri        the namespace URI of the name, or NULL or "" for
 *                   no namespace
 * @param localName  the local name
 * @param value      the value, which gets a reference of its own, or
 *                   a copy if it holds constants of an expression, so
 *                   that the binding does not depend on that
 *                   expression; NULL removes the binding
 * @returns 0, or -1 if an argument is invalid or memory allocation
 *          failed
 */
int
xp3BindVariable(xp3DynamicContext *ctx, const xmlChar *uri,
                const xmlChar *localName, xp3Sequence *value) {
    xp3BoundVariable *var;
    xp3Value *copy = NULL;
    int i;

    if ((ctx == NULL) || (localName == NULL))
        return(-1);
    if ((uri != NULL) && (*uri == 0))
        uri = NULL;
    /*
     * The value may hold constants of an expression, such as the
     * argument of an extension function, and a function item made in
     * an evaluation keeps the values it captures without copying
     * them (doc/DESIGN.md 4.1), so the binding gets its own copy.
     */
    if (value != NULL) {
        copy = xp3ValueDetach(xp3ValueRef(value));
        if (copy == NULL)
            return(-1);
    }

    for (i = 0; i < ctx->variableCount; i++) {
        var = &ctx->variables[i];
        if (!xmlStrEqual(var->uri, uri) ||
            !xmlStrEqual(var->localName, localName))
            continue;
        if (value == NULL) {
            xmlFree(var->uri);
            xmlFree(var->localName);
            xp3ValueUnref(var->value);
            ctx->variables[i] = ctx->variables[--ctx->variableCount];
        } else {
            xp3ValueUnref(var->value);
            var->value = copy;
        }
        return(0);
    }
    if (value == NULL)
        return(0);

    if (ctx->variableCount >= ctx->variableMax) {
        xp3BoundVariable *vars;
        int max;

        if ((ctx->variableMax > INT_MAX / 2) ||
            ((size_t) ctx->variableMax >
             SIZE_MAX / 2 / sizeof(xp3BoundVariable))) {
            xp3ValueUnref(copy);
            return(-1);
        }
        max = (ctx->variableMax > 0) ? ctx->variableMax * 2 : 8;
        vars = xmlRealloc(ctx->variables,
                          (size_t) max * sizeof(xp3BoundVariable));
        if (vars == NULL) {
            xp3ValueUnref(copy);
            return(-1);
        }
        ctx->variables = vars;
        ctx->variableMax = max;
    }
    var = &ctx->variables[ctx->variableCount];
    var->uri = (uri != NULL) ? xmlStrdup(uri) : NULL;
    var->localName = xmlStrdup(localName);
    if (((uri != NULL) && (var->uri == NULL)) || (var->localName == NULL)) {
        xmlFree(var->uri);
        xmlFree(var->localName);
        xp3ValueUnref(copy);
        return(-1);
    }
    var->value = copy;
    ctx->variableCount++;
    return(0);
}

/**
 * Limit the number of items in the sequences an evaluation builds. A
 * longer sequence raises the error XPDY0130. The default is 10 million,
 * the same as libxml2's limit on node-sets. Integer ranges such as
 * (1 to 100000000) are not stored item by item and don't count, and
 * parts of an expression that compiling evaluated already, such as the
 * (1, 2, 3) in (1, 2, 3)[2], build no sequences when evaluated.
 *
 * @param ctx  the context
 * @param max  the most items, at least 1
 * @returns 0, or -1 if an argument is invalid
 */
int
xp3SetMaxSequenceLength(xp3DynamicContext *ctx, size_t max) {
    if ((ctx == NULL) || (max == 0))
        return(-1);
    ctx->maxSequenceLength = max;
    return(0);
}

/**
 * Limit the steps of work one evaluation may take: each expression
 * evaluated, each node an axis visits, each pair of values a general
 * comparison tries, each item of an expanded range, and each 256 bytes
 * of strings that comparisons and functions read or make. Past the
 * limit, the evaluation fails with the error XPDY0130. The count starts
 * again with each evaluation. The default is 0, no limit, as for
 * libxml2's XPath operation limit, so an expression takes as long as
 * its input makes it; expressions from untrusted sources need a limit.
 * Parts of an expression that compiling evaluated already take no
 * steps, and the C code of an extension function isn't counted, only
 * the conversion of its arguments and result.
 *
 * @param ctx  the context
 * @param max  the most steps, or 0 for no limit
 * @returns 0, or -1 if ctx is NULL
 */
int
xp3SetMaxSteps(xp3DynamicContext *ctx, uint64_t max) {
    if (ctx == NULL)
        return(-1);
    ctx->maxOperations = max;
    return(0);
}

/**
 * Limit the nesting of an evaluation, so that deep recursion fails
 * with the error XPDY0130 instead of overflowing the stack. A level
 * is an expression being evaluated, inside the expressions it is part
 * of: $a * ($b + 1) takes three levels, for the multiplication, the
 * addition and $b, and a part of an expression that compiling
 * evaluated already takes one. The default is 1450, the most levels
 * that compiling accepts in the tree of an expression: evaluation
 * only recurses into the parts of the expression it evaluates, so no
 * expression that compiles reaches it unless it recurses through
 * function items. The deepest tree fits in 768 KB of stack, the
 * budget of the nesting that compiling accepts (doc/DESIGN.md 7.3). A
 * higher limit needs a larger stack. The limit can't be switched off.
 *
 * @param ctx  the context
 * @param max  the most levels, at least 1
 * @returns 0, or -1 if an argument is invalid
 */
int
xp3SetMaxDepth(xp3DynamicContext *ctx, unsigned int max) {
    if ((ctx == NULL) || (max == 0))
        return(-1);
    ctx->maxDepth = max;
    return(0);
}

/**
 * Set per-evaluation data for extension functions, which they read
 * with xp3FunctionUserData(): for example the handler object of a
 * binding, when an expression compiled once is evaluated with
 * different handlers.
 *
 * @param ctx       the context
 * @param userData  any pointer, never freed by the library
 * @returns 0, or -1 if ctx is NULL
 */
int
xp3SetDynamicContextUserData(xp3DynamicContext *ctx, void *userData) {
    if (ctx == NULL)
        return(-1);
    ctx->userData = userData;
    return(0);
}

/**
 * Set the current dateTime of the evaluations, instead of reading the
 * system clock. Unless xp3SetImplicitTimezone() sets one, its timezone
 * is also the implicit timezone, which comparisons use for dates and
 * times without a timezone. Both stay the same for the whole of each
 * evaluation, as XPath requires.
 *
 * @param ctx       the context
 * @param dateTime  an xs:dateTime in its lexical form, with a timezone,
 *                  such as "2026-11-19T11:25:47.050651+01:00"; NULL
 *                  goes back to the system clock
 * @returns 0, or -1 if ctx is NULL or the string is not an xs:dateTime
 *          with a timezone
 */
int
xp3SetCurrentDateTime(xp3DynamicContext *ctx, const xmlChar *dateTime) {
    xp3DateTime value;

    if (ctx == NULL)
        return(-1);
    if (dateTime == NULL) {
        ctx->hasCurrentDateTime = 0;
        return(0);
    }
    if (xp3DateTimeParse(XP3_TYPE_DATE_TIME_STAMP, dateTime, &value) !=
        XP3_ERR_OK)
        return(-1);
    ctx->currentDateTime = value;
    ctx->hasCurrentDateTime = 1;
    return(0);
}

/**
 * Set the implicit timezone of the evaluations, which comparisons use
 * for dates and times without a timezone. By default it is the
 * timezone of the current dateTime set with xp3SetCurrentDateTime(),
 * or else the local offset of the system when an evaluation first
 * needs it.
 *
 * @param ctx      the context
 * @param minutes  the offset from UTC in minutes, -840 to 840 (-14:00
 *                 to +14:00), or #XP3_TIMEZONE_LOCAL to go back to the
 *                 default
 * @returns 0, or -1 if ctx is NULL or the offset is out of range
 */
int
xp3SetImplicitTimezone(xp3DynamicContext *ctx, int minutes) {
    if (ctx == NULL)
        return(-1);
    if (minutes == XP3_TIMEZONE_LOCAL) {
        ctx->hasImplicitTimezone = 0;
        return(0);
    }
    if ((minutes < -XP3_TIMEZONE_MAX) || (minutes > XP3_TIMEZONE_MAX))
        return(-1);
    ctx->implicitTimezone = minutes;
    ctx->hasImplicitTimezone = 1;
    return(0);
}

/**
 * Set the function that fn:trace calls. Without one, fn:trace returns
 * its argument and does nothing else: the library never writes to
 * stderr on its own. Calls of fn:trace are never evaluated while
 * compiling, so the function is called once for each call that an
 * evaluation makes, in the order the evaluation makes them.
 *
 * @param ctx       the dynamic context
 * @param func      the function, or NULL for none
 * @param userData  passed to func
 * @returns 0, or -1 if ctx is NULL
 */
int
xp3SetTraceFunc(xp3DynamicContext *ctx, xp3TraceFunc func, void *userData) {
    if (ctx == NULL)
        return(-1);
    ctx->traceFunc = func;
    ctx->traceData = userData;
    return(0);
}

/**
 * Set the document resolver. Without one, fn:doc raises FODC0002 and
 * fn:doc-available returns false for every URI. fn:doc and
 * fn:doc-available are never evaluated while compiling, and an
 * evaluation calls the resolver at most once per absolute URI, at most
 * XP3_MAX_DOC_URIS times; each call counts as steps against
 * xp3SetMaxSteps().
 *
 * @param ctx       the dynamic context
 * @param resolver  the resolver, or NULL for none
 * @param userData  passed to the resolver
 * @returns 0, or -1 if ctx is NULL
 */
int
xp3SetDocumentResolver(xp3DynamicContext *ctx, xp3DocumentResolver resolver,
                       void *userData) {
    if (ctx == NULL)
        return(-1);
    ctx->docResolver = resolver;
    ctx->docResolverData = userData;
    return(0);
}

/**
 * Set the text resolver, which fn:unparsed-text,
 * fn:unparsed-text-lines, fn:unparsed-text-available and fn:json-doc
 * read text resources from. Without one, there are none: they raise
 * FOUT1170, or return false, for every URI. These functions are never
 * evaluated while compiling, and an evaluation calls the resolver at
 * most once per absolute URI, whichever of them asks, at most
 * XP3_MAX_TEXT_URIS times; each call counts as steps against
 * xp3SetMaxSteps(), and so do the bytes it returns and each text
 * decoded from them.
 *
 * @param ctx       the dynamic context
 * @param resolver  the resolver, or NULL for none
 * @param userData  passed to the resolver
 * @returns 0, or -1 if ctx is NULL
 */
int
xp3SetTextResolver(xp3DynamicContext *ctx, xp3TextResolver resolver,
                   void *userData) {
    if (ctx == NULL)
        return(-1);
    ctx->textResolver = resolver;
    ctx->textResolverData = userData;
    return(0);
}

/**
 * Set the environment variables that fn:environment-variable and
 * fn:available-environment-variables see (XPath 3.1, 2.1.2). By default
 * there are none, so an expression reads nothing of the process
 * environment unless the application passes it, for example environ.
 *
 * The strings are copied, so the caller may free or change them after
 * the call. Each evaluation sees the list as it was when it started,
 * even if it is set again meanwhile, as F&O 3.1, 14.6.8 requires of a
 * snapshot. An entry without '=' is skipped, and so is a later entry
 * with the name of an earlier one: names are unique, compared by code
 * point on every platform. A name ends at the first '=' after its first
 * character, so the per-drive entries of Windows, whose names start
 * with '=' (such as "=C:"), keep their names.
 * fn:available-environment-variables gives the names in the order of
 * the list.
 *
 * @param ctx  the dynamic context
 * @param env  a NULL-terminated array of "NAME=VALUE" strings in UTF-8,
 *             the format of environ; NULL for none
 * @returns 0, or -1 if ctx is NULL, an entry isn't UTF-8 or is longer
 *          than the maximum string length, or memory allocation
 *          failed; the list set before then stays
 */
int
xp3SetEnvironment(xp3DynamicContext *ctx, const char *const *env) {
    xp3Environment *list = NULL;

    if (ctx == NULL)
        return(-1);
    if ((env != NULL) && (xp3EnvironmentNew(env, &list) < 0))
        return(-1);
    xp3EnvironmentUnref(ctx->environment);
    ctx->environment = list;
    return(0);
}

/*
 * Evaluation state
 */

/* The focus: the context item, position and size (XPath 3.1, 2.1.2) */
typedef struct {
    xp3Item item;               /* borrowed from the sequence iterated */
    int present;
    uint64_t position;          /* 1-based */
    uint64_t size;
} xp3Focus;

typedef struct {
    xp3Value **slots;           /* one reference each, or NULL */
    int slotCount;
    xp3Focus focus;
    xp3DocOrder *order;         /* created when first needed */
    xp3RegexCache *regexes;     /* created when first needed */
    xp3DocCache *docs;          /* created when first needed */
    xp3TextCache *texts;        /* created when first needed */
    xp3Tree **trees;            /* the trees calls built, one reference
                                 * each, held until the evaluation ends
                                 * (doc/DESIGN.md 4.6) */
    size_t treeCount;
    size_t treeCap;
    size_t maxItems;
    xp3LanguageLevel level;
    const xp3StaticNamespaces *namespaces; /* of the expression, for
                                 * casting strings to xs:QName, the
                                 * calendar of the date formatting
                                 * functions and the decimal format of
                                 * fn:format-number, NULL if it kept
                                 * none */
    const xmlChar *baseUri;     /* the static base URI the expression
                                 * keeps, or NULL */
    const xp3DecimalFormats *decimalFormats; /* that the expression
                                 * keeps for fn:format-number, NULL if
                                 * it kept none */
    xp3TraceFunc traceFunc;     /* of the dynamic context, or NULL */
    void *traceData;
    xp3DocumentResolver docResolver; /* of the dynamic context, or
                                 * NULL */
    void *docResolverData;
    xp3TextResolver textResolver; /* of the dynamic context, or NULL */
    void *textResolverData;
    xp3Environment *environment; /* of the dynamic context, one
                                 * reference held until the evaluation
                                 * ends, or NULL */
    xp3RandomSeed randomSeed;   /* of fn:random-number-generator
                                 * without a seed */
    uint64_t operations;        /* steps taken so far */
    uint64_t maxOperations;     /* 0 for no limit */
    unsigned int depth;         /* calls of evalNode() active */
    unsigned int maxDepth;      /* the most at once, never 0 */
    size_t maxBytes;            /* folding only: most bytes of a value,
                                 * see evalCheckSize(); 0 for no limit */
    void *userData;             /* of the dynamic context */
    xp3Clock clock;             /* the current dateTime and implicit
                                 * timezone, not available while
                                 * folding */
    const xp3Expr *expr;        /* whose tree is evaluated, and whose
                                 * slots, level and static context the
                                 * fields above are; NULL while
                                 * folding, which makes no function
                                 * items */
    xp3Error *err;              /* the first error */
} xp3Eval;

static xp3Value *
evalExpr(xp3Eval *ev, const xp3AstNode *node);

/* Record an error at a node, unless one is recorded already. */
static void
evalErrorV(xp3Eval *ev, xp3ErrCode code, const xp3AstNode *node,
           const char *format, va_list args) {
    if (ev->err != NULL)
        return;
    if (code == XP3_ERR_NO_MEMORY) {
        ev->err = xp3ErrorNoMemory();
        return;
    }
    ev->err = xp3ErrorNewV(code, (node != NULL) ? node->line : 0,
                           (node != NULL) ? node->column : 0, format, args);
}

static void
evalError(xp3Eval *ev, xp3ErrCode code, const xp3AstNode *node,
          const char *format, ...) {
    va_list args;

    va_start(args, format);
    evalErrorV(ev, code, node, format, args);
    va_end(args);
}

static void
evalNoMemory(xp3Eval *ev) {
    evalError(ev, XP3_ERR_NO_MEMORY, NULL, NULL);
}

/* Record the failure of a builder or iterator: memory or the limit */
static void
evalBuildError(xp3Eval *ev, xp3ErrCode code, const xp3AstNode *node) {
    if ((code == XP3_ERR_LIMIT) && (ev->maxBytes > 0))
        evalError(ev, XP3_ERR_LIMIT, node,
                  "a sequence would have more than %lu items or %lu bytes",
                  (unsigned long) ev->maxItems,
                  (unsigned long) ev->maxBytes);
    else if (code == XP3_ERR_LIMIT)
        evalError(ev, XP3_ERR_LIMIT, node,
                  "a sequence would have more than %lu items",
                  (unsigned long) ev->maxItems);
    else
        evalNoMemory(ev);
}

/*
 * Count steps of work: each expression evaluated, each node an axis
 * visits, each pair a general comparison tries, each item of an
 * expanded range, and each XP3_BYTES_PER_STEP bytes of strings that
 * comparisons and functions read or make. Past the limit, the
 * evaluation fails with LIMIT. Returns 0 or -1.
 */
static int
evalSteps(xp3Eval *ev, const xp3AstNode *node, uint64_t steps) {
    ev->operations += steps;
    if ((ev->maxOperations > 0) && (ev->operations > ev->maxOperations)) {
        evalError(ev, XP3_ERR_LIMIT, node, "the evaluation needs more than "
                  "%llu steps", (unsigned long long) ev->maxOperations);
        return(-1);
    }
    return(0);
}

static int
evalCount(xp3Eval *ev, const xp3AstNode *node) {
    return(evalSteps(ev, node, 1));
}

static void
builderInit(const xp3Eval *ev, xp3SeqBuilder *builder) {
    xp3SeqBuilderInit(builder);
    builder->max = ev->maxItems;
    builder->maxBytes = ev->maxBytes;
}

static xp3Value *
builderFinish(xp3Eval *ev, xp3SeqBuilder *builder) {
    size_t bytes = builder->bytes;
    xp3Value *value = xp3SeqBuilderFinish(builder);

    if (value == NULL) {
        evalNoMemory(ev);
        return(NULL);
    }
    if (evalSteps(ev, NULL, bytes / XP3_BYTES_PER_STEP) < 0) {
        xp3ValueUnref(value);
        return(NULL);
    }
    return(value);
}

/* Start building a map within the limits of the evaluation: as many
 * entries as a sequence may have items, and while folding the bytes
 * of a value (D88) */
static void
mapBuilderInit(const xp3Eval *ev, xp3MapBuilder *builder) {
    xp3MapBuilderInit(builder, ev->maxItems, ev->maxBytes);
}

/* Record the failure of a map builder: memory or the limit */
static void
evalMapError(xp3Eval *ev, xp3ErrCode code, const xp3AstNode *node) {
    if ((code == XP3_ERR_LIMIT) && (ev->maxBytes > 0))
        evalError(ev, XP3_ERR_LIMIT, node,
                  "a map would have more than %lu entries or %lu bytes",
                  (unsigned long) ev->maxItems,
                  (unsigned long) ev->maxBytes);
    else if (code == XP3_ERR_LIMIT)
        evalError(ev, XP3_ERR_LIMIT, node,
                  "a map would have more than %lu entries",
                  (unsigned long) ev->maxItems);
    else
        evalNoMemory(ev);
}

/* Count the steps of a map operation: one, and its work (D88), which
 * starts again from zero. Returns 0 or -1. */
static int
evalMapWork(xp3Eval *ev, const xp3AstNode *node, xp3MapWork *work) {
    uint64_t steps = 1 + work->steps + work->bytes / XP3_BYTES_PER_STEP;

    work->steps = 0;
    work->bytes = 0;
    return(evalSteps(ev, node, steps));
}

/* Start building an array within the limits of the evaluation, as a
 * map: as many members as a sequence may have items, and while folding
 * the bytes of a value (D92) */
static void
arrayBuilderInit(const xp3Eval *ev, xp3ArrayBuilder *builder) {
    xp3ArrayBuilderInit(builder, ev->maxItems, ev->maxBytes);
}

/* Record the failure of an array builder: memory or the limit */
static void
evalArrayError(xp3Eval *ev, xp3ErrCode code, const xp3AstNode *node) {
    if ((code == XP3_ERR_LIMIT) && (ev->maxBytes > 0))
        evalError(ev, XP3_ERR_LIMIT, node,
                  "an array would have more than %lu members or %lu "
                  "bytes", (unsigned long) ev->maxItems,
                  (unsigned long) ev->maxBytes);
    else if (code == XP3_ERR_LIMIT)
        evalError(ev, XP3_ERR_LIMIT, node,
                  "an array would have more than %lu members",
                  (unsigned long) ev->maxItems);
    else
        evalNoMemory(ev);
}

/* Count the steps of building an array, its work (D92), which starts
 * again from zero. Returns 0 or -1. */
static int
evalArrayWork(xp3Eval *ev, const xp3AstNode *node, xp3ArrayWork *work) {
    uint64_t steps = work->steps + work->bytes / XP3_BYTES_PER_STEP;

    work->steps = 0;
    work->bytes = 0;
    return(evalSteps(ev, node, steps));
}

/* Add a member to an array being built, counting its work. Takes over
 * the reference to member. Returns 0, or -1 after recording an
 * error. */
static int
arrayAdd(xp3Eval *ev, xp3ArrayBuilder *builder, xp3Value *member,
         const xp3AstNode *node) {
    xp3ArrayWork work = { 0, 0 };
    xp3ErrCode err = xp3ArrayBuilderAdd(builder, member, &work);

    if (err != XP3_ERR_OK) {
        evalArrayError(ev, err, node);
        return(-1);
    }
    return(evalArrayWork(ev, node, &work));
}

/* A sequence of one item, taking over its reference */
static xp3Value *
evalSingle(xp3Eval *ev, xp3Item item) {
    xp3Value *value = xp3ValueSingle(item);

    if (value == NULL)
        evalNoMemory(ev);
    return(value);
}

/* A sequence of one array, from a builder, which is empty afterwards.
 * Returns NULL after recording an error. */
static xp3Value *
arrayFinish(xp3Eval *ev, xp3ArrayBuilder *builder) {
    xp3Array *array = xp3ArrayBuilderFinish(builder);

    if (array == NULL) {
        evalNoMemory(ev);
        return(NULL);
    }
    return(evalSingle(ev, xp3ItemFromArray(array)));
}

static xp3Value *
evalBoolean(xp3Eval *ev, int value) {
    xp3Atomic *atomic = xp3AtomicNewBoolean(value);

    if (atomic == NULL) {
        evalNoMemory(ev);
        return(NULL);
    }
    return(evalSingle(ev, xp3ItemFromAtomic(atomic)));
}

/* The name of a node as written, for messages. Unprefixed function
 * names resolve to the fn namespace and are shown without it. */
static const char *
displayName(const xp3AstNode *node, char *buf, size_t size) {
    const char *local = node->text ? (const char *) node->text : "";

    if (node->prefix != NULL)
        snprintf(buf, size, "%s:%s", (const char *) node->prefix, local);
    else if ((node->uri != NULL) &&
             !xmlStrEqual(node->uri, BAD_CAST XP3_NS_FN))
        snprintf(buf, size, "Q{%s}%s", (const char *) node->uri, local);
    else
        snprintf(buf, size, "%s", local);
    return(buf);
}

/*
 * Effective boolean value
 */

/* Whether a type is xs:string, a type derived from it, xs:anyURI or
 * xs:untypedAtomic */
static int
isStringLike(xp3TypeId type) {
    return(xp3TypeDerivesFrom(type, XP3_TYPE_STRING) ||
           (type == XP3_TYPE_ANY_URI) || (type == XP3_TYPE_UNTYPED_ATOMIC));
}

/**
 * Compute the effective boolean value of a sequence (XPath 3.1,
 * 2.4.3): false for the empty sequence, true if the first item is a
 * node, and for a single atomic value its boolean value, string
 * length or numeric value.
 *
 * @param value   the sequence
 * @param result  set to 0 or 1
 * @returns XP3_ERR_OK, XP3_ERR_FORG0006 if the sequence has none, or
 *          XP3_ERR_NO_MEMORY
 */
xp3ErrCode
xp3EffectiveBoolean(const xp3Value *value, int *result) {
    const xp3Atomic *atomic;
    xp3ErrCode ret = XP3_ERR_OK;
    xp3Item item;
    int found;

    *result = 0;
    found = xp3ValueItemAt(value, 0, &item);
    if (found < 0)
        return(XP3_ERR_NO_MEMORY);
    if (found == 0)
        return(XP3_ERR_OK);
    if (item.kind == XP3_ITEM_NODE) {
        xp3ItemUnref(item);
        *result = 1;
        return(XP3_ERR_OK);
    }
    if ((item.kind != XP3_ITEM_ATOMIC) || (xp3ValueCount(value) > 1)) {
        xp3ItemUnref(item);
        return(XP3_ERR_FORG0006);
    }

    atomic = item.u.atomic;
    switch (xp3TypeRepresentation(atomic->type)) {
        case XP3_REP_BOOLEAN:
            *result = atomic->u.boolean;
            break;
        case XP3_REP_STRING:
            if (isStringLike(atomic->type))
                *result = (atomic->u.str[0] != 0);
            else
                ret = XP3_ERR_FORG0006;
            break;
        case XP3_REP_DECIMAL:
            *result = (xp3DecimalSign(atomic->u.dec) != 0);
            break;
        case XP3_REP_FLOAT:
            *result = (atomic->u.f != 0) && !isnan(atomic->u.f);
            break;
        case XP3_REP_DOUBLE:
            *result = (atomic->u.d != 0) && !isnan(atomic->u.d);
            break;
        default:
            ret = XP3_ERR_FORG0006;
            break;
    }
    xp3ItemUnref(item);
    return(ret);
}

/*
 * Evaluate an expression to its effective boolean value. Returns 0 or
 * 1, or -1 on error.
 */
static int
evalCondition(xp3Eval *ev, const xp3AstNode *node) {
    xp3Value *value = evalExpr(ev, node);
    xp3ErrCode err;
    int result;

    if (value == NULL)
        return(-1);
    err = xp3EffectiveBoolean(value, &result);
    xp3ValueUnref(value);
    if (err == XP3_ERR_OK)
        return(result);
    if (err == XP3_ERR_FORG0006)
        evalError(ev, err, node, "the condition has no effective "
                  "boolean value: it is not empty, does not start with a "
                  "node, and is not a single boolean, string or number");
    else
        evalNoMemory(ev);
    return(-1);
}

/*
 * Primary expressions
 */

static XP3_NOINLINE xp3Value *
evalLiteral(xp3Eval *ev, const xp3AstNode *node) {
    size_t len = strlen((const char *) node->text);
    xp3Atomic *atomic = NULL;

    switch (node->kind) {
        case XP3_AST_INTEGER:
        case XP3_AST_DECIMAL: {
            int isInteger = (node->kind == XP3_AST_INTEGER);
            xp3Decimal *dec;
            xp3ErrCode err;

            err = xp3DecimalParse(node->text, len, isInteger, &dec);
            if (err == XP3_ERR_LIMIT) {
                evalError(ev, err, node, "the number %.40s... has too "
                          "many digits", (const char *) node->text);
                return(NULL);
            }
            if (err != XP3_ERR_OK) {
                evalNoMemory(ev);
                return(NULL);
            }
            atomic = xp3AtomicNewDecimal(isInteger ? XP3_TYPE_INTEGER :
                                                     XP3_TYPE_DECIMAL, dec);
            break;
        }
        case XP3_AST_DOUBLE: {
            double number;

            if (xp3DoubleParse((const char *) node->text, &number) < 0) {
                evalNoMemory(ev);
                return(NULL);
            }
            atomic = xp3AtomicNewDouble(number);
            break;
        }
        default:
            atomic = xp3AtomicNewString(XP3_TYPE_STRING, node->text, len);
            break;
    }
    if (atomic == NULL) {
        evalNoMemory(ev);
        return(NULL);
    }
    return(evalSingle(ev, xp3ItemFromAtomic(atomic)));
}

static XP3_NOINLINE xp3Value *
evalVarRef(xp3Eval *ev, const xp3AstNode *node) {
    char name[XP3_NAME_BUF];

    if ((node->op < 0) || (node->op >= ev->slotCount) ||
        (ev->slots[node->op] == NULL)) {
        evalError(ev, XP3_ERR_XPDY0002, node, "variable $%s has no value",
                  displayName(node, name, sizeof(name)));
        return(NULL);
    }
    return(xp3ValueRef(ev->slots[node->op]));
}

static XP3_NOINLINE xp3Value *
evalContextItem(xp3Eval *ev, const xp3AstNode *node) {
    if (!ev->focus.present) {
        evalError(ev, XP3_ERR_XPDY0002, node, "the context item is absent");
        return(NULL);
    }
    return(evalSingle(ev, xp3ItemRef(ev->focus.item)));
}

/* a, b, c: the items of each in turn */
static XP3_NOINLINE xp3Value *
evalSequence(xp3Eval *ev, const xp3AstNode *node) {
    const xp3AstNode *child;
    xp3SeqBuilder builder;

    builderInit(ev, &builder);
    for (child = node->first; child != NULL; child = child->next) {
        xp3Value *value = evalExpr(ev, child);
        xp3ErrCode err;

        if (value == NULL) {
            xp3SeqBuilderClear(&builder);
            return(NULL);
        }
        err = xp3SeqBuilderAddValue(&builder, value);
        xp3ValueUnref(value);
        if (err != XP3_ERR_OK) {
            evalBuildError(ev, err, node);
            xp3SeqBuilderClear(&builder);
            return(NULL);
        }
    }
    return(builderFinish(ev, &builder));
}

/*
 * Predicates
 */

/* Whether a numeric value equals a position */
static int
numericEquals(const xp3Atomic *atomic, uint64_t position) {
    int64_t integer;

    switch (xp3TypeRepresentation(atomic->type)) {
        case XP3_REP_DECIMAL:
            return((xp3DecimalToInt64(atomic->u.dec, &integer) == 0) &&
                   (integer > 0) && ((uint64_t) integer == position));
        case XP3_REP_FLOAT:
            return((double) atomic->u.f == (double) position);
        default:
            return(atomic->u.d == (double) position);
    }
}

/*
 * Whether an item passes a predicate (XPath 3.1, 3.3.3): a single
 * number selects the item at that position, anything else counts by
 * its effective boolean value. The focus is set by the caller. Returns
 * 0 or 1, or -1 on error.
 */
static int
predicateKeeps(xp3Eval *ev, const xp3AstNode *pred) {
    const xp3AstNode *expr = pred->first;
    xp3Value *value;
    xp3Item item;
    int ret = -2;

    value = evalExpr(ev, expr);
    if (value == NULL)
        return(-1);
    if (xp3ValueCount(value) == 1) {
        int found = xp3ValueItemAt(value, 0, &item);

        if (found < 0) {
            evalNoMemory(ev);
            ret = -1;
        } else if ((item.kind == XP3_ITEM_ATOMIC) &&
                   ((xp3TypeRepresentation(item.u.atomic->type) ==
                     XP3_REP_DECIMAL) ||
                    (xp3TypeRepresentation(item.u.atomic->type) ==
                     XP3_REP_FLOAT) ||
                    (xp3TypeRepresentation(item.u.atomic->type) ==
                     XP3_REP_DOUBLE))) {
            ret = numericEquals(item.u.atomic, ev->focus.position);
        }
        if (found > 0)
            xp3ItemUnref(item);
    }
    if (ret == -2) {
        xp3ErrCode err;
        int result;

        err = xp3EffectiveBoolean(value, &result);
        if (err == XP3_ERR_OK) {
            ret = result;
        } else {
            ret = -1;
            if (err == XP3_ERR_FORG0006)
                evalError(ev, err, expr, "the predicate is neither a "
                          "number nor has an effective boolean value");
            else
                evalNoMemory(ev);
        }
    }
    xp3ValueUnref(value);
    return(ret);
}

/*
 * Filter items in place with a predicate, their positions counted in
 * the order given. The items dropped are released. Returns 0 or -1.
 */
static int
applyPredicate(xp3Eval *ev, const xp3AstNode *pred, xp3Item *items,
               size_t *count) {
    xp3Focus saved = ev->focus;
    size_t kept = 0;
    size_t i;
    int ret = 0;

    for (i = 0; i < *count; i++) {
        int keep = 0;

        if (ret == 0) {
            ev->focus.item = items[i];
            ev->focus.present = 1;
            ev->focus.position = i + 1;
            ev->focus.size = *count;
            keep = predicateKeeps(ev, pred);
            if (keep < 0)
                ret = -1;
        }
        if (keep > 0)
            items[kept++] = items[i];
        else
            xp3ItemUnref(items[i]);
    }
    *count = kept;
    ev->focus = saved;
    return(ret);
}

/*
 * Steps
 */

/* Whether a node matches a NAME_TEST, which also needs the principal
 * node kind of the axis: attributes on the attribute axis, elements
 * elsewhere */
static int
matchesName(const xp3AstNode *test, xmlNodePtr node, xp3NodeKind kind) {
    if (xp3NodeGetKind(node) != kind)
        return(0);
    switch (test->op) {
        case XP3_NAMETEST_ANY:
            return(1);
        case XP3_NAMETEST_ANY_LOCAL:
            return(xmlStrEqual(test->uri, xp3NodeNamespaceUri(node)));
        case XP3_NAMETEST_ANY_NS:
            return(xmlStrEqual(test->text, xp3NodeLocalName(node)));
        default:
            return(xmlStrEqual(test->text, xp3NodeLocalName(node)) &&
                   xmlStrEqual(test->uri, xp3NodeNamespaceUri(node)));
    }
}

/*
 * Whether the type annotation of an untyped node matches the type T in
 * element(N, T) or attribute(N, T). Without a schema, elements are
 * xs:untyped and attributes xs:untypedAtomic, so T must be one of
 * those or an ancestor type (XPath 3.1, 2.5.5.3 and 2.5.5.5).
 */
static int
matchesAnnotation(const xp3AstNode *seqType, xp3NodeKind kind) {
    int type = seqType->first->op;

    if (kind == XP3_NODE_ELEMENT)
        return((type == XP3_SCHEMA_UNTYPED) || (type == XP3_SCHEMA_ANY));
    return((type == XP3_TYPE_UNTYPED_ATOMIC) ||
           (type == XP3_TYPE_ANY_ATOMIC) || (type == XP3_SCHEMA_ANY_SIMPLE) ||
           (type == XP3_SCHEMA_ANY));
}

static int
matchesKind(const xp3AstNode *test, xmlNodePtr node);

/* document-node(E): exactly one element child, which matches E, and
 * no text children (XPath 3.1, 2.5.5.2) */
static int
matchesDocument(const xp3AstNode *test, xmlNodePtr node) {
    xmlNodePtr child = NULL;
    xmlNodePtr element = NULL;

    if (xp3NodeGetKind(node) != XP3_NODE_DOCUMENT)
        return(0);
    if (test->first == NULL)
        return(1);
    while ((child = xp3AxisNext(XP3_AXIS_CHILD, node, child)) != NULL) {
        xp3NodeKind kind = xp3NodeGetKind(child);

        if ((kind == XP3_NODE_TEXT) ||
            ((kind == XP3_NODE_ELEMENT) && (element != NULL)))
            return(0);
        if (kind == XP3_NODE_ELEMENT)
            element = child;
    }
    return((element != NULL) && matchesKind(test->first, element));
}

/* Whether a node matches a KIND_TEST */
static int
matchesKind(const xp3AstNode *test, xmlNodePtr node) {
    xp3NodeKind kind = xp3NodeGetKind(node);
    const xp3AstNode *child;

    switch (test->op) {
        case XP3_KIND_ANY:
            return(1);
        case XP3_KIND_TEXT:
            return(kind == XP3_NODE_TEXT);
        case XP3_KIND_COMMENT:
            return(kind == XP3_NODE_COMMENT);
        case XP3_KIND_PI:
            return((kind == XP3_NODE_PI) &&
                   ((test->text == NULL) ||
                    xmlStrEqual(test->text, xp3NodeLocalName(node))));
        case XP3_KIND_DOCUMENT:
            return(matchesDocument(test, node));
        case XP3_KIND_ELEMENT:
        case XP3_KIND_ATTRIBUTE: {
            xp3NodeKind wanted = (test->op == XP3_KIND_ELEMENT) ?
                                 XP3_NODE_ELEMENT : XP3_NODE_ATTRIBUTE;

            if (kind != wanted)
                return(0);
            for (child = test->first; child != NULL; child = child->next) {
                if (child->kind == XP3_AST_NAME_TEST) {
                    if (!matchesName(child, node, wanted))
                        return(0);
                } else if (!matchesAnnotation(child, wanted)) {
                    return(0);
                }
            }
            return(1);
        }
        default:
            /* namespace-node() and the schema tests, which static
             * analysis rejects */
            return(0);
    }
}

static int
isReverseAxis(xp3Axis axis) {
    return((axis == XP3_AXIS_PARENT) || (axis == XP3_AXIS_ANCESTOR) ||
           (axis == XP3_AXIS_ANCESTOR_OR_SELF) ||
           (axis == XP3_AXIS_PRECEDING_SIBLING) ||
           (axis == XP3_AXIS_PRECEDING));
}

/*
 * An axis step from the context node (XPath 3.1, 3.3.2): the nodes of
 * the axis that match the node test, filtered by the predicates with
 * positions in axis order, and returned in document order.
 */
static XP3_NOINLINE xp3Value *
evalStep(xp3Eval *ev, const xp3AstNode *step) {
    const xp3AstNode *test = step->first;
    const xp3AstNode *pred;
    xp3Axis axis = (xp3Axis) step->op;
    xp3NodeKind principal = (axis == XP3_AXIS_ATTRIBUTE) ?
                            XP3_NODE_ATTRIBUTE : XP3_NODE_ELEMENT;
    xp3SeqBuilder builder;
    xmlNodePtr context;
    xmlNodePtr node = NULL;

    if (!ev->focus.present) {
        evalError(ev, XP3_ERR_XPDY0002, step,
                  "an axis step needs a context node, and the context "
                  "item is absent");
        return(NULL);
    }
    if (ev->focus.item.kind != XP3_ITEM_NODE) {
        evalError(ev, XP3_ERR_XPTY0020, step,
                  "the context item of an axis step is not a node");
        return(NULL);
    }
    context = ev->focus.item.u.node;

    builderInit(ev, &builder);
    while ((node = xp3AxisNext(axis, context, node)) != NULL) {
        int match = (test->kind == XP3_AST_NAME_TEST) ?
                    matchesName(test, node, principal) :
                    matchesKind(test, node);
        xp3ErrCode err;

        if (evalCount(ev, step) < 0) {
            xp3SeqBuilderClear(&builder);
            return(NULL);
        }
        if (!match)
            continue;
        err = xp3SeqBuilderAdd(&builder, xp3ItemFromNode(node));
        if (err != XP3_ERR_OK) {
            evalBuildError(ev, err, step);
            xp3SeqBuilderClear(&builder);
            return(NULL);
        }
    }

    for (pred = test->next; pred != NULL; pred = pred->next) {
        if (applyPredicate(ev, pred, builder.items, &builder.count) < 0) {
            xp3SeqBuilderClear(&builder);
            return(NULL);
        }
    }

    if (isReverseAxis(axis) && (builder.count > 1)) {
        size_t low = 0;
        size_t high = builder.count - 1;

        while (low < high) {
            xp3Item tmp = builder.items[low];

            builder.items[low++] = builder.items[high];
            builder.items[high--] = tmp;
        }
    }
    return(builderFinish(ev, &builder));
}

/*
 * Paths
 */

static xp3ErrCode
evalSortNodes(xp3Eval *ev, xp3SeqBuilder *builder) {
    if (ev->order == NULL) {
        ev->order = xp3DocOrderNew();
        if (ev->order == NULL)
            return(XP3_ERR_NO_MEMORY);
    }
    return(xp3DocOrderSort(ev->order, builder->items, &builder->count));
}

/* "/" at the start of a path: the root of the context node, which must
 * be a document node (XPath 3.1, 3.3) */
static xp3Value *
evalRoot(xp3Eval *ev, const xp3AstNode *path) {
    xmlNodePtr root;

    if (!ev->focus.present) {
        evalError(ev, XP3_ERR_XPDY0002, path,
                  "a path starting with / needs a context node, and the "
                  "context item is absent");
        return(NULL);
    }
    if (ev->focus.item.kind != XP3_ITEM_NODE) {
        evalError(ev, XP3_ERR_XPTY0020, path,
                  "a path starting with / needs a context node, and the "
                  "context item is not a node");
        return(NULL);
    }
    root = xp3NodeRoot(ev->focus.item.u.node);
    if (xp3NodeGetKind(root) != XP3_NODE_DOCUMENT) {
        evalError(ev, XP3_ERR_XPDY0050, path,
                  "the root of the context node is not a document node");
        return(NULL);
    }
    return(evalSingle(ev, xp3ItemFromNode(root)));
}

/*
 * E1/E2 (XPath 3.1, 3.3.1.1): E2 for each node of E1 as the context
 * item. A result of nodes only is sorted into document order without
 * duplicates; a result without nodes is kept in order; a mix is an
 * error.
 */
static xp3Value *
evalPathStep(xp3Eval *ev, xp3Value *input, const xp3AstNode *right) {
    uint64_t size = xp3ValueCount(input);
    xp3Focus saved = ev->focus;
    xp3SeqBuilder builder;
    xp3Iter iter;
    xp3Item item;
    size_t nodes = 0;
    size_t others = 0;
    int found;

    builderInit(ev, &builder);
    xp3IterInit(&iter, input);
    while ((found = xp3IterNext(&iter, &item)) > 0) {
        xp3Value *value;
        xp3Iter results;
        xp3Item result;
        int more;

        if (item.kind != XP3_ITEM_NODE) {
            xp3ItemUnref(item);
            evalError(ev, XP3_ERR_XPTY0019, right,
                      "the left side of / contains an item that is not a "
                      "node");
            goto error;
        }
        ev->focus.item = item;
        ev->focus.present = 1;
        ev->focus.position = iter.pos;
        ev->focus.size = size;
        value = evalExpr(ev, right);
        ev->focus = saved;
        xp3ItemUnref(item);
        if (value == NULL)
            goto error;

        xp3IterInit(&results, value);
        while ((more = xp3IterNext(&results, &result)) > 0) {
            xp3ErrCode err;

            if (result.kind == XP3_ITEM_NODE)
                nodes++;
            else
                others++;
            err = xp3SeqBuilderAdd(&builder, result);
            if (err != XP3_ERR_OK) {
                evalBuildError(ev, err, right);
                xp3ValueUnref(value);
                goto error;
            }
        }
        xp3ValueUnref(value);
        if (more < 0) {
            evalNoMemory(ev);
            goto error;
        }
    }
    if (found < 0) {
        evalNoMemory(ev);
        goto error;
    }

    if ((nodes > 0) && (others > 0)) {
        evalError(ev, XP3_ERR_XPTY0018, right,
                  "the last step of a path returns both nodes and other "
                  "items");
        goto error;
    }
    /* One context node and an axis step give document order already */
    if ((nodes > 1) && !(right->flags & XP3_AST_SORTED) &&
        ((size > 1) || (right->kind != XP3_AST_STEP))) {
        xp3ErrCode err = evalSortNodes(ev, &builder);

        if (err != XP3_ERR_OK) {
            if (err == XP3_ERR_NO_MEMORY)
                evalNoMemory(ev);
            else
                evalError(ev, err, right, "a node of the result is not "
                          "part of the data model");
            goto error;
        }
    }
    return(builderFinish(ev, &builder));

error:
    xp3SeqBuilderClear(&builder);
    return(NULL);
}

static XP3_NOINLINE xp3Value *
evalPath(xp3Eval *ev, const xp3AstNode *path) {
    const xp3AstNode *child = path->first;
    xp3Value *current;

    if (path->op == XP3_PATH_ROOT) {
        current = evalRoot(ev, path);
    } else {
        current = evalExpr(ev, child);
        child = child->next;
    }
    for (; (child != NULL) && (current != NULL); child = child->next) {
        xp3Value *next = evalPathStep(ev, current, child);

        xp3ValueUnref(current);
        current = next;
    }
    return(current);
}

/*
 * Filter a value with the predicates from *pred on, up to the first
 * postfix that is not one, positions counted in sequence order (XPath
 * 3.1, 3.2.1). Sets *pred to the last predicate applied. Takes over
 * the reference to value.
 */
static XP3_NOINLINE xp3Value *
filterValue(xp3Eval *ev, xp3Value *value, const xp3AstNode **pred) {
    const xp3AstNode *child = *pred;
    xp3SeqBuilder builder;
    xp3ErrCode err;

    builderInit(ev, &builder);
    err = xp3SeqBuilderAddValue(&builder, value);
    xp3ValueUnref(value);
    if (err != XP3_ERR_OK) {
        evalBuildError(ev, err, child);
        xp3SeqBuilderClear(&builder);
        return(NULL);
    }
    for (;;) {
        if (applyPredicate(ev, child, builder.items, &builder.count) < 0) {
            xp3SeqBuilderClear(&builder);
            return(NULL);
        }
        if ((child->next == NULL) ||
            (child->next->kind != XP3_AST_PREDICATE))
            break;
        child = child->next;
    }
    *pred = child;
    return(builderFinish(ev, &builder));
}

/*
 * Maps (XPath 3.1, 3.11.1), arrays (3.11.2) and the lookup operator
 * (3.11.3)
 */

static xp3Value *
atomize(xp3Eval *ev, xp3Value *value, const xp3AstNode *node);

static xp3Atomic *
castUntyped(xp3Eval *ev, xp3Atomic *value, xp3TypeId type,
            const xp3AstNode *node);

/* Add the items of a value to a sequence being built. Returns 0, or -1
 * after recording an error. */
static int
addValueItems(xp3Eval *ev, xp3SeqBuilder *builder, const xp3Value *value,
              const xp3AstNode *node) {
    xp3ErrCode err = xp3SeqBuilderAddValue(builder, value);

    if (err != XP3_ERR_OK) {
        evalBuildError(ev, err, node);
        return(-1);
    }
    return(0);
}

/* map:get (F&O 3.1, 17.1.6): the value of a key of a map, or the empty
 * sequence if the map doesn't have it. Returns NULL after recording an
 * error. */
static xp3Value *
evalMapGet(xp3Eval *ev, const xp3Map *map, const xp3Atomic *key,
           const xp3AstNode *node) {
    xp3MapWork work = { 0, 0 };
    xp3Value *value;
    int found;

    found = xp3MapGet(map, key, &value, &work);
    if (found < 0) {
        evalNoMemory(ev);
        return(NULL);
    }
    if (evalMapWork(ev, node, &work) < 0) {
        xp3ValueUnref(value);
        return(NULL);
    }
    if (found == 0)
        return(xp3ValueEmpty());
    return(value);
}

/* Add the value of a key of a map to a sequence being built. Returns
 * 0, or -1 after recording an error. */
static int
addMapValue(xp3Eval *ev, xp3SeqBuilder *builder, const xp3Map *map,
            const xp3Atomic *key, const xp3AstNode *node) {
    xp3Value *value = evalMapGet(ev, map, key, node);
    int ret;

    if (value == NULL)
        return(-1);
    ret = addValueItems(ev, builder, value, node);
    xp3ValueUnref(value);
    return(ret);
}

/*
 * array:get (F&O 3.1, 17.3.2), for a call of an array (XPath 3.1,
 * 3.11.2.2) and a lookup in one (3.11.3.1): the member at a position,
 * one atomic value. The position is converted to xs:integer by the
 * function conversion rules (3.1.5.2), so an untyped value is cast
 * [err:FORG0001] and a value of any other type that is not an
 * xs:integer is XPTY0004. A position outside 1 to the size of the
 * array, also one beyond 64 bits, is FOAY0001. Returns the member with
 * a reference, or NULL after recording an error.
 */
static xp3Value *
evalArrayGet(xp3Eval *ev, const xp3Array *array, xp3Atomic *position,
             const xp3AstNode *node) {
    xp3Atomic *cast = NULL;
    size_t index;
    int found;

    if (evalCount(ev, node) < 0)
        return(NULL);
    if (position->type == XP3_TYPE_UNTYPED_ATOMIC) {
        cast = castUntyped(ev, xp3AtomicRef(position), XP3_TYPE_INTEGER,
                           node);
        if (cast == NULL)
            return(NULL);
        position = cast;
    }
    if (!xp3TypeDerivesFrom(position->type, XP3_TYPE_INTEGER)) {
        evalError(ev, XP3_ERR_XPTY0004, node, "the position in an array "
                  "is an xs:%s, where xs:integer is expected",
                  (const char *) xp3TypeLocalName(position->type));
        return(NULL);
    }
    found = xp3ArrayPosition(position, array->size, &index);
    xp3AtomicUnref(cast);
    if (!found) {
        evalError(ev, XP3_ERR_FOAY0001, node, "the position is outside "
                  "the array of %lu members", (unsigned long) array->size);
        return(NULL);
    }
    return(xp3ValueRef(array->members[index]));
}

/*
 * The key of a map constructor entry (3.11.1.1): atomized, which a
 * function item or map as key fails with FOTY0013, and exactly one
 * atomic value. Returns the key with a reference, or NULL after
 * recording an error.
 */
static xp3Atomic *
evalMapKey(xp3Eval *ev, const xp3AstNode *expr) {
    xp3Value *value = evalExpr(ev, expr);
    xp3Item item;

    if (value != NULL)
        value = atomize(ev, value, expr);
    if (value == NULL)
        return(NULL);
    if (xp3ValueCount(value) != 1) {
        const char *problem = "a sequence of more than one item";

        if (xp3ValueCount(value) == 0)
            problem = "the empty sequence";
        evalError(ev, XP3_ERR_XPTY0004, expr, "the key of a map entry is "
                  "%s, not one atomic value", problem);
        xp3ValueUnref(value);
        return(NULL);
    }
    if (xp3ValueItemAt(value, 0, &item) <= 0) {
        evalNoMemory(ev);
        xp3ValueUnref(value);
        return(NULL);
    }
    xp3ValueUnref(value);
    return(item.u.atomic);
}

/*
 * map { K: V, ... } (XPath 3.1, 3.11.1.1). Each key is evaluated, then
 * its value, from left to right, and a key that is there already is
 * XQDY0137 when it is put in, so map{1: 2, 1: 1 div 0} raises
 * FOAR0001 (D87).
 */
static XP3_NOINLINE xp3Value *
evalMap(xp3Eval *ev, const xp3AstNode *node) {
    const xp3AstNode *entry;
    xp3MapBuilder builder;
    xp3MapWork work = { 0, 0 };
    xp3Map *map;

    mapBuilderInit(ev, &builder);
    for (entry = node->first; entry != NULL; entry = entry->next) {
        xp3Atomic *key = evalMapKey(ev, entry->first);
        xp3Value *value;
        xp3ErrCode err;
        int found;

        if (key == NULL)
            goto error;
        value = evalExpr(ev, entry->last);
        if (value == NULL) {
            xp3AtomicUnref(key);
            goto error;
        }
        err = xp3MapBuilderPut(&builder, key, value, XP3_MAP_KEEP, &found,
                               &work);
        if (err != XP3_ERR_OK) {
            evalMapError(ev, err, entry);
            goto error;
        }
        if (evalMapWork(ev, entry, &work) < 0)
            goto error;
        if (found) {
            evalError(ev, XP3_ERR_XQDY0137, entry->first, "two entries "
                      "of the map have the same key");
            goto error;
        }
    }
    map = xp3MapBuilderFinish(&builder);
    if (map == NULL) {
        evalNoMemory(ev);
        return(NULL);
    }
    return(evalSingle(ev, xp3ItemFromMap(map)));

error:
    xp3MapBuilderClear(&builder);
    return(NULL);
}

/*
 * [E, ...] (XPath 3.1, 3.11.2.1): an array of a member per expression,
 * the whole value of it, so [(), (27, 17, 0)] has two members.
 */
static XP3_NOINLINE xp3Value *
evalArraySquare(xp3Eval *ev, const xp3AstNode *node) {
    const xp3AstNode *child;
    xp3ArrayBuilder builder;

    arrayBuilderInit(ev, &builder);
    for (child = node->first; child != NULL; child = child->next) {
        xp3Value *member = evalExpr(ev, child);

        if ((member == NULL) || (arrayAdd(ev, &builder, member, child) < 0))
            goto error;
    }
    return(arrayFinish(ev, &builder));

error:
    xp3ArrayBuilderClear(&builder);
    return(NULL);
}

/*
 * array { E } (3.11.2.1): an array of a member per item of E, so
 * array { (), (27, 17, 0) } has three members, and array { } none.
 */
static XP3_NOINLINE xp3Value *
evalArrayCurly(xp3Eval *ev, const xp3AstNode *node) {
    xp3ArrayBuilder builder;
    xp3Value *value;
    xp3Iter iter;
    xp3Item item;
    int found;

    if (node->first == NULL)
        value = xp3ValueEmpty();
    else
        value = evalExpr(ev, node->first);
    if (value == NULL)
        return(NULL);
    arrayBuilderInit(ev, &builder);
    xp3IterInit(&iter, value);
    while ((found = xp3IterNext(&iter, &item)) > 0) {
        xp3Value *member = evalSingle(ev, item);

        if ((member == NULL) || (arrayAdd(ev, &builder, member, node) < 0))
            goto error;
    }
    if (found < 0) {
        evalNoMemory(ev);
        goto error;
    }
    xp3ValueUnref(value);
    return(arrayFinish(ev, &builder));

error:
    xp3ArrayBuilderClear(&builder);
    xp3ValueUnref(value);
    return(NULL);
}

/*
 * The keys of a lookup that has some (3.11.3.1): the xs:string of an
 * NCName, the xs:integer of an IntegerLiteral, or fn:data(S) for a
 * ParenthesizedExpr, evaluated with the focus of the lookup. Returns
 * NULL after recording an error.
 */
static xp3Value *
lookupKeys(xp3Eval *ev, const xp3AstNode *lookup) {
    size_t len;
    xp3Atomic *atomic;
    xp3Decimal *dec;
    xp3Value *value;
    xp3ErrCode err;

    if (lookup->op == XP3_LOOKUP_EXPR) {
        value = evalExpr(ev, lookup->first);
        if (value == NULL)
            return(NULL);
        return(atomize(ev, value, lookup->first));
    }
    len = strlen((const char *) lookup->text);
    if (lookup->op == XP3_LOOKUP_INTEGER) {
        err = xp3DecimalParse(lookup->text, len, 1, &dec);
        if (err == XP3_ERR_LIMIT) {
            evalError(ev, err, lookup, "the number %.40s... has too many "
                      "digits", (const char *) lookup->text);
            return(NULL);
        }
        atomic = NULL;
        if (err == XP3_ERR_OK)
            atomic = xp3AtomicNewDecimal(XP3_TYPE_INTEGER, dec);
    } else {
        atomic = xp3AtomicNewString(XP3_TYPE_STRING, lookup->text, len);
    }
    if (atomic == NULL) {
        evalNoMemory(ev);
        return(NULL);
    }
    return(evalSingle(ev, xp3ItemFromAtomic(atomic)));
}

/* Add the values of a map to a sequence being built, in the order of
 * map:keys, for ?* (D86). Returns 0, or -1 after recording an
 * error. */
static int
addMapValues(xp3Eval *ev, xp3SeqBuilder *builder, const xp3Map *map,
             const xp3AstNode *node) {
    xp3MapIter iter;
    xp3Atomic *key;
    xp3Value *value;

    xp3MapIterInit(&iter, map);
    while (xp3MapIterNext(&iter, &key, &value) > 0) {
        if ((evalCount(ev, node) < 0) ||
            (addValueItems(ev, builder, value, node) < 0))
            return(-1);
    }
    return(0);
}

/* Add the values of keys of a map to a sequence being built, in the
 * order of the keys, which are atomic values. Returns 0, or -1 after
 * recording an error. */
static int
addMapValuesOf(xp3Eval *ev, xp3SeqBuilder *builder, const xp3Map *map,
               const xp3Value *keys, const xp3AstNode *node) {
    xp3Iter iter;
    xp3Item key;
    int found;

    xp3IterInit(&iter, keys);
    while ((found = xp3IterNext(&iter, &key)) > 0) {
        int ret = addMapValue(ev, builder, map, key.u.atomic, node);

        xp3ItemUnref(key);
        if (ret < 0)
            return(-1);
    }
    if (found < 0) {
        evalNoMemory(ev);
        return(-1);
    }
    return(0);
}

/* Add the members of an array to a sequence being built, in order, for
 * ?*: concatenated, not flattened. Returns 0, or -1 after recording an
 * error. */
static int
addArrayMembers(xp3Eval *ev, xp3SeqBuilder *builder, const xp3Array *array,
                const xp3AstNode *node) {
    size_t i;

    for (i = 0; i < array->size; i++) {
        if ((evalCount(ev, node) < 0) ||
            (addValueItems(ev, builder, array->members[i], node) < 0))
            return(-1);
    }
    return(0);
}

/* Add the members of an array at positions to a sequence being built,
 * in the order of the positions, which are atomic values. Returns 0,
 * or -1 after recording an error. */
static int
addArrayMembersAt(xp3Eval *ev, xp3SeqBuilder *builder,
                  const xp3Array *array, const xp3Value *positions,
                  const xp3AstNode *node) {
    xp3Iter iter;
    xp3Item position;
    int found;

    xp3IterInit(&iter, positions);
    while ((found = xp3IterNext(&iter, &position)) > 0) {
        xp3Value *member = evalArrayGet(ev, array, position.u.atomic, node);
        int ret = -1;

        xp3ItemUnref(position);
        if (member != NULL)
            ret = addValueItems(ev, builder, member, node);
        xp3ValueUnref(member);
        if (ret < 0)
            return(-1);
    }
    if (found < 0) {
        evalNoMemory(ev);
        return(-1);
    }
    return(0);
}

/* What an item that isn't a map or an array is, for messages */
static const char *
lookupProblem(xp3Item item) {
    if (item.kind == XP3_ITEM_NODE)
        return("a node");
    if (item.kind == XP3_ITEM_ATOMIC)
        return("an atomic value");
    return("a function item");
}

/*
 * Apply a lookup to the items of a value (3.11.3): E?S for postfix
 * lookups, and ?S on the context item. Each item must be a map or an
 * array [err:XPTY0004]. An array takes positions only, so ?name on
 * one is XPTY0004 (evalArrayGet()). The result has the values or
 * members for each item in turn, for each key in turn: for ?(S), S is
 * evaluated once, and only if E isn't empty, as `for $e in E, $s in
 * fn:data(S) return $e($s)` gives (D87). Takes over the reference to
 * input.
 */
static XP3_NOINLINE xp3Value *
lookupValue(xp3Eval *ev, xp3Value *input, const xp3AstNode *lookup) {
    xp3Value *keys = NULL;
    xp3SeqBuilder builder;
    xp3Iter iter;
    xp3Item item;
    int found;

    if (xp3ValueCount(input) == 0)
        return(input);
    if (lookup->op != XP3_LOOKUP_WILDCARD) {
        keys = lookupKeys(ev, lookup);
        if (keys == NULL) {
            xp3ValueUnref(input);
            return(NULL);
        }
    }
    builderInit(ev, &builder);
    xp3IterInit(&iter, input);
    while ((found = xp3IterNext(&iter, &item)) > 0) {
        int ret = -1;

        if ((item.kind == XP3_ITEM_ARRAY) && (keys == NULL))
            ret = addArrayMembers(ev, &builder, item.u.array, lookup);
        else if (item.kind == XP3_ITEM_ARRAY)
            ret = addArrayMembersAt(ev, &builder, item.u.array, keys,
                                    lookup);
        else if (item.kind != XP3_ITEM_MAP)
            evalError(ev, XP3_ERR_XPTY0004, lookup, "the lookup operator "
                      "is applied to %s, not to a map or an array",
                      lookupProblem(item));
        else if (keys == NULL)
            ret = addMapValues(ev, &builder, item.u.map, lookup);
        else
            ret = addMapValuesOf(ev, &builder, item.u.map, keys, lookup);
        xp3ItemUnref(item);
        if (ret < 0)
            goto error;
    }
    if (found < 0) {
        evalNoMemory(ev);
        goto error;
    }
    xp3ValueUnref(keys);
    xp3ValueUnref(input);
    return(builderFinish(ev, &builder));

error:
    xp3SeqBuilderClear(&builder);
    xp3ValueUnref(keys);
    xp3ValueUnref(input);
    return(NULL);
}

/* ?S without a left side (3.11.3.1): a lookup on the context item */
static XP3_NOINLINE xp3Value *
evalUnaryLookup(xp3Eval *ev, const xp3AstNode *node) {
    xp3Value *input;

    if (!ev->focus.present) {
        evalError(ev, XP3_ERR_XPDY0002, node, "the context item of the "
                  "lookup is absent");
        return(NULL);
    }
    input = evalSingle(ev, xp3ItemRef(ev->focus.item));
    if (input == NULL)
        return(NULL);
    return(lookupValue(ev, input, node));
}

static xp3Value *
callTargetWith(xp3Eval *ev, xp3Value *target, const xp3AstNode *left,
               const xp3AstNode *first, int count, const xp3AstNode *node);

/* A primary expression with postfixes: predicates (XPath 3.1, 3.2.1),
 * dynamic function calls (3.2.2) and lookups (3.11.3.2), applied in
 * order */
static XP3_NOINLINE xp3Value *
evalFilter(xp3Eval *ev, const xp3AstNode *node) {
    const xp3AstNode *child = node->first;
    xp3Value *value = evalExpr(ev, child);

    for (child = child->next; (child != NULL) && (value != NULL);
         child = child->next) {
        if (child->kind == XP3_AST_PREDICATE) {
            value = filterValue(ev, value, &child);
        } else if (child->kind == XP3_AST_DYNAMIC_CALL) {
            /* The function is the value so far. Called from here
             * directly, as a recursive function stacks this frame. */
            value = callTargetWith(ev, value, NULL, child->first,
                                   (int) xp3AstChildCount(child), child);
        } else {
            value = lookupValue(ev, value, child);
        }
    }
    return(value);
}

/*
 * for, let, some and every
 *
 * These loop over their bindings instead of recursing per binding: a
 * long list of bindings is not nesting, so the parser's depth limit
 * doesn't bound it, and recursion would overflow the stack.
 */

/* One binding of a for or quantified expression while it iterates */
typedef struct {
    const xp3AstNode *binding;
    xp3Value *value;            /* the sequence it ranges over */
    xp3Iter iter;
    xp3Value *current;          /* the item bound now, as a sequence */
    xp3Value *saved;            /* the slot before */
} xp3ClauseState;

/* Called with every combination of items bound: 0 to go on, 1 to
 * stop, -1 on error */
typedef int (*xp3ClauseVisit)(xp3Eval *ev, const xp3AstNode *last,
                              void *data);

/*
 * Bind each combination of the items of the BINDING nodes from first
 * on, in order, and call visit with the expression after them.
 * Returns 0 when done, 1 if visit stopped, or -1 on error.
 */
static int
forEachBinding(xp3Eval *ev, const xp3AstNode *first, xp3ClauseVisit visit,
               void *data) {
    const xp3AstNode *last = first;
    xp3ClauseState *states;
    size_t count = 0;
    size_t depth;
    size_t i;
    int ret = 0;

    while (last->kind == XP3_AST_BINDING) {
        count++;
        last = last->next;
    }
    if (count > SIZE_MAX / sizeof(xp3ClauseState)) {
        evalNoMemory(ev);
        return(-1);
    }
    states = xmlMalloc(count * sizeof(xp3ClauseState));
    if (states == NULL) {
        evalNoMemory(ev);
        return(-1);
    }
    for (i = 0; i < count; i++) {
        states[i].binding = (i == 0) ? first : states[i - 1].binding->next;
        states[i].value = NULL;
        states[i].current = NULL;
        states[i].saved = ev->slots[states[i].binding->op];
    }

    /* Odometer: depth is the binding whose next item comes next */
    depth = 0;
    states[0].value = evalExpr(ev, first->first);
    if (states[0].value == NULL)
        ret = -1;
    else
        xp3IterInit(&states[0].iter, states[0].value);
    while (ret == 0) {
        xp3ClauseState *state = &states[depth];
        xp3Item item;
        int found = xp3IterNext(&state->iter, &item);

        if (found < 0) {
            evalNoMemory(ev);
            ret = -1;
            break;
        }
        if (found == 0) {
            /* This binding is done: back to the one before */
            ev->slots[state->binding->op] = state->saved;
            xp3ValueUnref(state->current);
            state->current = NULL;
            xp3ValueUnref(state->value);
            state->value = NULL;
            if (depth == 0)
                break;
            depth--;
            continue;
        }
        /* Unbind the previous item before releasing it */
        ev->slots[state->binding->op] = state->saved;
        xp3ValueUnref(state->current);
        state->current = evalSingle(ev, item);
        if (state->current == NULL) {
            ret = -1;
            break;
        }
        ev->slots[state->binding->op] = state->current;
        if (depth + 1 == count) {
            ret = visit(ev, last, data);
            continue;
        }
        depth++;
        state = &states[depth];
        state->value = evalExpr(ev, state->binding->first);
        if (state->value == NULL) {
            ret = -1;
            break;
        }
        xp3IterInit(&state->iter, state->value);
    }

    /* Restore the slots, innermost first, after an error or a stop */
    for (i = count; i > 0; i--) {
        xp3ClauseState *state = &states[i - 1];

        if (state->current != NULL)
            ev->slots[state->binding->op] = state->saved;
        xp3ValueUnref(state->current);
        xp3ValueUnref(state->value);
    }
    xmlFree(states);
    return(ret);
}

/* for: add the value of the return expression to the builder */
static int
visitFor(xp3Eval *ev, const xp3AstNode *last, void *data) {
    xp3SeqBuilder *builder = data;
    xp3Value *value = evalExpr(ev, last);
    xp3ErrCode err;

    if (value == NULL)
        return(-1);
    err = xp3SeqBuilderAddValue(builder, value);
    xp3ValueUnref(value);
    if (err != XP3_ERR_OK) {
        evalBuildError(ev, err, last);
        return(-1);
    }
    return(0);
}

static XP3_NOINLINE xp3Value *
evalFor(xp3Eval *ev, const xp3AstNode *node) {
    xp3SeqBuilder builder;

    builderInit(ev, &builder);
    if (forEachBinding(ev, node->first, visitFor, &builder) < 0) {
        xp3SeqBuilderClear(&builder);
        return(NULL);
    }
    return(builderFinish(ev, &builder));
}

/* some and every: stop at the first binding that decides the result */
typedef struct {
    int isSome;
    int result;
} xp3Quantifier;

static int
visitQuantified(xp3Eval *ev, const xp3AstNode *last, void *data) {
    xp3Quantifier *quantifier = data;
    int result = evalCondition(ev, last);

    if (result < 0)
        return(-1);
    if (result != quantifier->isSome)
        return(0);
    quantifier->result = result;
    return(1);
}

static XP3_NOINLINE xp3Value *
evalQuantified(xp3Eval *ev, const xp3AstNode *node) {
    xp3Quantifier quantifier;

    quantifier.isSome = (node->kind == XP3_AST_SOME);
    quantifier.result = !quantifier.isSome;
    if (forEachBinding(ev, node->first, visitQuantified, &quantifier) < 0)
        return(NULL);
    return(evalBoolean(ev, quantifier.result));
}

/* let $x := E, ...: bind each value in turn, then the return
 * expression */
static XP3_NOINLINE xp3Value *
evalLet(xp3Eval *ev, const xp3AstNode *node) {
    const xp3AstNode *clause;
    struct {
        const xp3AstNode *binding;
        xp3Value *saved;        /* the slot before */
    } *bindings;
    xp3Value *ret = NULL;
    size_t count = 0;
    size_t bound = 0;

    for (clause = node->first; clause->kind == XP3_AST_BINDING;
         clause = clause->next)
        count++;
    if (count > SIZE_MAX / sizeof(*bindings)) {
        evalNoMemory(ev);
        return(NULL);
    }
    bindings = xmlMalloc(count * sizeof(*bindings));
    if (bindings == NULL) {
        evalNoMemory(ev);
        return(NULL);
    }
    for (clause = node->first; clause->kind == XP3_AST_BINDING;
         clause = clause->next) {
        xp3Value *value = evalExpr(ev, clause->first);

        if (value == NULL)
            break;
        bindings[bound].binding = clause;
        bindings[bound].saved = ev->slots[clause->op];
        bound++;
        ev->slots[clause->op] = value;
    }
    if (bound == count)
        ret = evalExpr(ev, clause);

    /* Unbind in reverse order */
    while (bound > 0) {
        bound--;
        xp3ValueUnref(ev->slots[bindings[bound].binding->op]);
        ev->slots[bindings[bound].binding->op] = bindings[bound].saved;
    }
    xmlFree(bindings);
    return(ret);
}

/*
 * Conditionals and logic
 */

static XP3_NOINLINE xp3Value *
evalIf(xp3Eval *ev, const xp3AstNode *node) {
    int condition = evalCondition(ev, node->first);

    if (condition < 0)
        return(NULL);
    return(evalExpr(ev, condition ? node->first->next : node->last));
}

/* and, or: the left side first, the right side only if needed */
static XP3_NOINLINE xp3Value *
evalLogical(xp3Eval *ev, const xp3AstNode *node) {
    int isOr = (node->op == XP3_OP_OR);
    int result = evalCondition(ev, node->first);

    if (result < 0)
        return(NULL);
    if (result != isOr) {
        result = evalCondition(ev, node->last);
        if (result < 0)
            return(NULL);
    }
    return(evalBoolean(ev, result));
}

/*
 * Not implemented yet
 */

static const char *const xp3OperatorNames[] = {
    "or", "and", "=", "!=", "<", "<=", ">", ">=", "eq", "ne", "lt", "le",
    "gt", "ge", "is", "<<", ">>", "||", "to", "+", "-", "*", "div", "idiv",
    "mod", "union", "intersect", "except", "!"
};

static const char *
operatorName(int op) {
    if ((op < 0) ||
        ((size_t) op >=
         sizeof(xp3OperatorNames) / sizeof(xp3OperatorNames[0])))
        return("?");
    return(xp3OperatorNames[op]);
}

static XP3_NOINLINE xp3Value *
evalUnsupported(xp3Eval *ev, const xp3AstNode *node) {
    char name[XP3_NAME_BUF];

    /* An arrow to a function expression, as => $f(), has no name */
    if (((node->kind == XP3_AST_FUNCTION_CALL) ||
         (node->kind == XP3_AST_ARROW)) && (node->text != NULL))
        evalError(ev, XP3_ERR_UNSUPPORTED, node, "the function %s#%d is "
                  "not implemented yet",
                  displayName(node, name, sizeof(name)),
                  (int) xp3AstChildCount(node));
    else if ((node->kind == XP3_AST_BINARY) || (node->kind == XP3_AST_UNARY))
        evalError(ev, XP3_ERR_UNSUPPORTED, node, "the operator %s is not "
                  "implemented yet", operatorName(node->op));
    else
        evalError(ev, XP3_ERR_UNSUPPORTED, node, "%s expressions are not "
                  "implemented yet", xp3AstKindName(node->kind));
    return(NULL);
}

/*
 * Atomization
 */

/* Whether a sequence holds nodes only */
static int
isAllNodes(const xp3Value *value) {
    size_t i;

    switch (value->shape) {
        case XP3_SEQ_EMPTY:
            return(1);
        case XP3_SEQ_SINGLE:
            return(value->u.single.kind == XP3_ITEM_NODE);
        case XP3_SEQ_ARRAY:
            for (i = 0; i < value->u.array.count; i++) {
                if (value->u.array.items[i].kind != XP3_ITEM_NODE)
                    return(0);
            }
            return(1);
        default:
            return(0);
    }
}

/* Whether a sequence holds atomic values only */
static int
isAllAtomic(const xp3Value *value) {
    size_t i;

    switch (value->shape) {
        case XP3_SEQ_SINGLE:
            return(value->u.single.kind == XP3_ITEM_ATOMIC);
        case XP3_SEQ_ARRAY:
            for (i = 0; i < value->u.array.count; i++) {
                if (value->u.array.items[i].kind != XP3_ITEM_ATOMIC)
                    return(0);
            }
            return(1);
        default:
            return(1);
    }
}

static int
enterCall(xp3Eval *ev, const xp3AstNode *node);

static int
atomizeArray(xp3Eval *ev, xp3SeqBuilder *builder, const xp3Array *array,
             const xp3AstNode *node);

/*
 * Add the atomized value of an item to a sequence being built (XPath
 * 3.1, 2.4.2): an atomic value itself, a node its typed value, an
 * array the atomized values of its members. A map or another function
 * item can't be atomized [err:FOTY0013]. Takes over the reference to
 * item. Returns 0, or -1 after recording an error.
 */
static int
atomizeItem(xp3Eval *ev, xp3SeqBuilder *builder, xp3Item item,
            const xp3AstNode *node) {
    xp3Atomic *atomic;
    xp3ErrCode err;
    int ret;

    switch (item.kind) {
        case XP3_ITEM_ATOMIC:
            err = xp3SeqBuilderAdd(builder, item);
            break;
        case XP3_ITEM_NODE:
            err = xp3NodeTypedValue(item.u.node, &atomic);
            xp3ItemUnref(item);
            if (err == XP3_ERR_LIMIT) {
                evalError(ev, err, node, "the string value of a node is "
                          "longer than 2 GB");
                return(-1);
            }
            if (err == XP3_ERR_OK)
                err = xp3SeqBuilderAdd(builder, xp3ItemFromAtomic(atomic));
            break;
        case XP3_ITEM_ARRAY:
            ret = atomizeArray(ev, builder, item.u.array, node);
            xp3ItemUnref(item);
            return(ret);
        case XP3_ITEM_MAP:
            xp3ItemUnref(item);
            evalError(ev, XP3_ERR_FOTY0013, node, "a map can't be "
                      "atomized");
            return(-1);
        default:
            /* Functions have no typed value */
            xp3ItemUnref(item);
            evalError(ev, XP3_ERR_FOTY0013, node, "a function item can't "
                      "be atomized");
            return(-1);
    }
    if (err != XP3_ERR_OK) {
        evalBuildError(ev, err, node);
        return(-1);
    }
    return(0);
}

/*
 * Add the atomized values of the members of an array to a sequence
 * being built, as $a?* ! fn:data(.) gives them (2.4.2). Each member
 * counts a step, and the array a level of the depth, since arrays in
 * members are atomized recursively (D92). Returns 0, or -1 after
 * recording an error.
 */
static int
atomizeArray(xp3Eval *ev, xp3SeqBuilder *builder, const xp3Array *array,
             const xp3AstNode *node) {
    size_t i;
    int ret = 0;

    if ((evalSteps(ev, node, array->size) < 0) || (enterCall(ev, node) < 0))
        return(-1);
    for (i = 0; (ret == 0) && (i < array->size); i++) {
        xp3Iter iter;
        xp3Item item;
        int found;

        xp3IterInit(&iter, array->members[i]);
        while ((ret == 0) && ((found = xp3IterNext(&iter, &item)) != 0)) {
            if (found < 0) {
                evalNoMemory(ev);
                ret = -1;
            } else {
                ret = atomizeItem(ev, builder, item, node);
            }
        }
    }
    ev->depth--;
    return(ret);
}

/*
 * Atomize a sequence (XPath 3.1, 2.4.2): nodes become their typed
 * values, and arrays the atomized values of their members. Takes over
 * the reference to value.
 */
static xp3Value *
atomize(xp3Eval *ev, xp3Value *value, const xp3AstNode *node) {
    xp3SeqBuilder builder;
    xp3Iter iter;
    xp3Item item;
    int found;

    if (isAllAtomic(value))
        return(value);
    builderInit(ev, &builder);
    xp3IterInit(&iter, value);
    while ((found = xp3IterNext(&iter, &item)) > 0) {
        if (atomizeItem(ev, &builder, item, node) < 0)
            goto error;
    }
    if (found < 0) {
        evalNoMemory(ev);
        goto error;
    }
    xp3ValueUnref(value);
    return(builderFinish(ev, &builder));

error:
    xp3SeqBuilderClear(&builder);
    xp3ValueUnref(value);
    return(NULL);
}

/*
 * Evaluate an operand that must be one atomic value or empty, as the
 * operands of arithmetic, value comparisons and casts. Sets *atomic to
 * the value with a reference, or to NULL for the empty sequence.
 * Returns 0, or -1 on error.
 */
static int
evalAtomic(xp3Eval *ev, const xp3AstNode *node, const char *what,
           xp3Atomic **atomic) {
    xp3Value *value = evalExpr(ev, node);
    xp3Item item;
    int ret = 0;

    *atomic = NULL;
    if (value != NULL)
        value = atomize(ev, value, node);
    if (value == NULL)
        return(-1);
    if (xp3ValueCount(value) > 1) {
        evalError(ev, XP3_ERR_XPTY0004, node, "the operand of %s is a "
                  "sequence of more than one item", what);
        ret = -1;
    } else if (xp3ValueCount(value) == 1) {
        if (xp3ValueItemAt(value, 0, &item) > 0) {
            *atomic = item.u.atomic;
        } else {
            evalNoMemory(ev);
            ret = -1;
        }
    }
    xp3ValueUnref(value);
    return(ret);
}

/* The name of an atomic type, for messages */
static const char *
typeName(xp3TypeId type) {
    const xmlChar *name = xp3TypeLocalName(type);

    return((name != NULL) ? (const char *) name : "?");
}

/*
 * Count the steps of casting a string to a date, time or duration
 * type: a step per XP3_BYTES_PER_STEP bytes read, as the string
 * functions count them (doc/DESIGN.md 7.3). Returns 0 or -1.
 */
static int
castSteps(xp3Eval *ev, const xp3AstNode *node, const xp3Atomic *value,
          xp3TypeId target) {
    xp3Representation rep = xp3TypeRepresentation(target);
    size_t len;

    if (xp3TypeRepresentation(value->type) != XP3_REP_STRING)
        return(0);
    if ((rep != XP3_REP_DATE_TIME) && (rep != XP3_REP_DURATION))
        return(0);
    len = strlen((const char *) value->u.str);
    return(evalSteps(ev, node, len / XP3_BYTES_PER_STEP));
}

/* Whether a cast goes from a string or untyped value to xs:QName,
 * which needs the namespaces of the expression */
static int
isStringToQName(xp3TypeId source, int target) {
    if (target != XP3_TYPE_QNAME)
        return(0);
    return(xp3TypeDerivesFrom(source, XP3_TYPE_STRING) ||
           (source == XP3_TYPE_UNTYPED_ATOMIC));
}

/*
 * Cast a string or untyped value to xs:QName with the namespaces of
 * the expression (F&O 3.1, 18.2). XPath 2.0 casts only a string
 * literal (XPath 2.0, 3.10.2) and no untyped value (F&O 1.0, 17.1.1):
 * anything else is a type error there.
 */
static xp3ErrCode
castStringToQName(const xp3Eval *ev, const xp3Atomic *value, int literal,
                  xp3Atomic **res) {
    *res = NULL;
    if ((ev->level == XP3_XPATH_20) && !literal)
        return(XP3_ERR_XPTY0004);
    return(xp3CastToQName(value->u.str, ev->namespaces, res));
}

/* Cast an untyped value for an operator, recording a failure. Takes
 * over the reference to value. */
static xp3Atomic *
castUntyped(xp3Eval *ev, xp3Atomic *value, xp3TypeId type,
            const xp3AstNode *node) {
    xp3Atomic *result;
    xp3ErrCode err;

    if (castSteps(ev, node, value, type) < 0) {
        xp3AtomicUnref(value);
        return(NULL);
    }
    if (type == XP3_TYPE_QNAME)
        err = castStringToQName(ev, value, 0, &result);
    else
        err = xp3CastAtomic(value, type, &result);
    if (err == XP3_ERR_FORG0001)
        evalError(ev, err, node, "the untyped value \"%.40s\" is not a "
                  "valid xs:%s", (const char *) value->u.str,
                  typeName(type));
    else if ((err == XP3_ERR_FODT0001) || (err == XP3_ERR_FODT0002))
        evalError(ev, err, node, "the untyped value \"%.40s\" is out of "
                  "the range of xs:%s", (const char *) value->u.str,
                  typeName(type));
    else if (err == XP3_ERR_XPTY0004)
        evalError(ev, err, node, "the untyped value \"%.40s\" can't be "
                  "cast to xs:%s", (const char *) value->u.str,
                  typeName(type));
    else if (err == XP3_ERR_FONS0004)
        evalError(ev, err, node, "the prefix of the untyped value "
                  "\"%.40s\" is not bound in the static context",
                  (const char *) value->u.str);
    else if (err == XP3_ERR_UNSUPPORTED)
        evalError(ev, err, node, "casting to xs:%s is not implemented "
                  "yet", typeName(type));
    else if (err != XP3_ERR_OK)
        evalNoMemory(ev);
    xp3AtomicUnref(value);
    return((err == XP3_ERR_OK) ? result : NULL);
}

/*
 * Arithmetic
 */

/* +, -, *, div, idiv, mod (XPath 3.1, 3.5) */
static XP3_NOINLINE xp3Value *
evalArithmetic(xp3Eval *ev, const xp3AstNode *node) {
    const char *name = operatorName(node->op);
    xp3Atomic *left;
    xp3Atomic *right = NULL;
    xp3Atomic *result;
    xp3ErrCode err;

    if (evalAtomic(ev, node->first, name, &left) < 0)
        return(NULL);
    if ((left != NULL) && (evalAtomic(ev, node->last, name, &right) < 0)) {
        xp3AtomicUnref(left);
        return(NULL);
    }
    if ((left == NULL) || (right == NULL)) {
        xp3AtomicUnref(left);
        xp3AtomicUnref(right);
        return(xp3ValueEmpty());
    }
    if (left->type == XP3_TYPE_UNTYPED_ATOMIC)
        left = castUntyped(ev, left, XP3_TYPE_DOUBLE, node->first);
    if ((left != NULL) && (right->type == XP3_TYPE_UNTYPED_ATOMIC))
        right = castUntyped(ev, right, XP3_TYPE_DOUBLE, node->last);
    if ((left == NULL) || (right == NULL)) {
        xp3AtomicUnref(left);
        xp3AtomicUnref(right);
        return(NULL);
    }
    err = xp3Arithmetic((xp3AstOp) node->op, left, right, &ev->clock,
                        &result);
    switch (err) {
        case XP3_ERR_OK:
            break;
        case XP3_ERR_XPTY0004:
            evalError(ev, err, node, "%s is not defined for xs:%s and xs:%s",
                      name, typeName(left->type), typeName(right->type));
            break;
        case XP3_ERR_FOAR0001:
            evalError(ev, err, node, "division by zero");
            break;
        case XP3_ERR_FOAR0002:
            evalError(ev, err, node, "the result of %s is too large, or "
                      "idiv got NaN or infinity", name);
            break;
        case XP3_ERR_FOCA0002:
            evalError(ev, err, node, "the quotient of idiv is too large "
                      "for xs:integer");
            break;
        case XP3_ERR_FOCA0005:
            evalError(ev, err, node, "%s of a duration by NaN", name);
            break;
        case XP3_ERR_FODT0001:
            evalError(ev, err, node, "the result of %s is beyond the "
                      "years -2147483647 to 2147483647", name);
            break;
        case XP3_ERR_FODT0002:
            evalError(ev, err, node, "the result of %s is too large for "
                      "a duration", name);
            break;
        case XP3_ERR_NEEDS_CONTEXT:
            evalError(ev, err, node, "subtracting xs:%s values without a "
                      "timezone needs the implicit timezone",
                      typeName(left->type));
            break;
        default:
            evalNoMemory(ev);
            break;
    }
    xp3AtomicUnref(left);
    xp3AtomicUnref(right);
    if (err != XP3_ERR_OK)
        return(NULL);
    return(evalSingle(ev, xp3ItemFromAtomic(result)));
}

/* Unary + and - (XPath 3.1, 3.5) */
static XP3_NOINLINE xp3Value *
evalUnary(xp3Eval *ev, const xp3AstNode *node) {
    const char *name = (node->op == XP3_OP_SUB) ? "unary -" : "unary +";
    xp3Atomic *value;
    xp3Atomic *result;
    xp3ErrCode err;

    if (evalAtomic(ev, node->first, name, &value) < 0)
        return(NULL);
    if (value == NULL)
        return(xp3ValueEmpty());
    if (value->type == XP3_TYPE_UNTYPED_ATOMIC) {
        value = castUntyped(ev, value, XP3_TYPE_DOUBLE, node->first);
        if (value == NULL)
            return(NULL);
    }
    if (!xp3TypeIsNumeric(value->type)) {
        evalError(ev, XP3_ERR_XPTY0004, node, "%s is not defined for xs:%s",
                  name, typeName(value->type));
        xp3AtomicUnref(value);
        return(NULL);
    }
    if (node->op == XP3_OP_SUB) {
        err = xp3NegateNumber(value, &result);
    } else if (xp3TypeIsInteger(value->type) &&
               (value->type != XP3_TYPE_INTEGER)) {
        /* Unary + gives an xs:integer for a derived integer type, as
         * unary - does (F&O 3.1, 4.2.7) */
        err = xp3CastAtomic(value, XP3_TYPE_INTEGER, &result);
    } else {
        return(evalSingle(ev, xp3ItemFromAtomic(value)));
    }
    xp3AtomicUnref(value);
    if (err != XP3_ERR_OK) {
        evalNoMemory(ev);
        return(NULL);
    }
    return(evalSingle(ev, xp3ItemFromAtomic(result)));
}

/*
 * Comparisons
 */

/* Record the failure of a comparison of two values */
static void
compareError(xp3Eval *ev, xp3ErrCode err, const xp3AstNode *node,
             const xp3Atomic *left, const xp3Atomic *right) {
    if (err == XP3_ERR_XPTY0004)
        evalError(ev, err, node, "xs:%s and xs:%s can't be compared with "
                  "%s", typeName(left->type), typeName(right->type),
                  operatorName(node->op));
    else if (err == XP3_ERR_NEEDS_CONTEXT)
        evalError(ev, err, node, "comparing xs:%s values without a "
                  "timezone needs the implicit timezone",
                  typeName(left->type));
    else
        evalNoMemory(ev);
}

/* Count the steps of comparing two values: a step per
 * XP3_BYTES_PER_STEP bytes of strings, binary values or digits, as the
 * string functions count them. Returns 0 or -1. */
static int
compareSteps(xp3Eval *ev, const xp3AstNode *node, const xp3Atomic *left,
             const xp3Atomic *right) {
    uint64_t bytes = (uint64_t) xp3AtomicSize(left, SIZE_MAX) +
                     xp3AtomicSize(right, SIZE_MAX);

    return(evalSteps(ev, node, bytes / XP3_BYTES_PER_STEP));
}

/* eq, ne, lt, le, gt, ge (XPath 3.1, 3.7.1): untyped values compare as
 * strings */
static XP3_NOINLINE xp3Value *
evalValueComparison(xp3Eval *ev, const xp3AstNode *node) {
    const char *name = operatorName(node->op);
    xp3Atomic *left;
    xp3Atomic *right = NULL;
    xp3ErrCode err;
    int result;

    if (evalAtomic(ev, node->first, name, &left) < 0)
        return(NULL);
    if ((left != NULL) && (evalAtomic(ev, node->last, name, &right) < 0)) {
        xp3AtomicUnref(left);
        return(NULL);
    }
    if ((left == NULL) || (right == NULL)) {
        xp3AtomicUnref(left);
        xp3AtomicUnref(right);
        return(xp3ValueEmpty());
    }
    if (compareSteps(ev, node, left, right) < 0) {
        xp3AtomicUnref(left);
        xp3AtomicUnref(right);
        return(NULL);
    }
    err = xp3CompareAtomics((xp3AstOp) node->op, left, right, ev->level,
                            &ev->clock, &result);
    if (err != XP3_ERR_OK)
        compareError(ev, err, node, left, right);
    xp3AtomicUnref(left);
    xp3AtomicUnref(right);
    return((err == XP3_ERR_OK) ? evalBoolean(ev, result) : NULL);
}

/*
 * The type an untyped value is cast to when compared with another
 * value in a general comparison (XPath 3.1, 3.7.2): xs:double for
 * numbers, xs:string for untyped values, the dynamic type of a date,
 * time or duration, so that an untyped value compared with an
 * xs:yearMonthDuration becomes one and can be ordered, and otherwise
 * the primitive type of the other value, so xs:anyURI for xs:anyURI,
 * which collapses whitespace.
 */
static xp3TypeId
generalTarget(xp3TypeId other) {
    xp3Representation rep = xp3TypeRepresentation(other);

    if (xp3TypeIsNumeric(other))
        return(XP3_TYPE_DOUBLE);
    if (other == XP3_TYPE_UNTYPED_ATOMIC)
        return(XP3_TYPE_STRING);
    if ((rep == XP3_REP_DURATION) || (rep == XP3_REP_DATE_TIME))
        return(other);
    return(xp3TypePrimitive(other));
}

/*
 * Compare one pair of a general comparison, casting an untyped value
 * to the type of the other. Returns 0 or 1, or -1 on error.
 */
static int
comparePair(xp3Eval *ev, const xp3AstNode *node, xp3Atomic *left,
            xp3Atomic *right) {
    xp3ErrCode err;
    int result = -1;

    xp3AtomicRef(left);
    xp3AtomicRef(right);
    if (left->type == XP3_TYPE_UNTYPED_ATOMIC)
        left = castUntyped(ev, left, generalTarget(right->type),
                           node->first);
    if ((left != NULL) && (right->type == XP3_TYPE_UNTYPED_ATOMIC))
        right = castUntyped(ev, right, generalTarget(left->type),
                            node->last);
    if ((left != NULL) && (right != NULL) &&
        (compareSteps(ev, node, left, right) == 0)) {
        err = xp3CompareAtomics((xp3AstOp) node->op, left, right,
                                ev->level, &ev->clock, &result);
        if (err != XP3_ERR_OK) {
            compareError(ev, err, node, left, right);
            result = -1;
        }
    }
    xp3AtomicUnref(left);
    xp3AtomicUnref(right);
    return(result);
}

/* =, !=, <, <=, >, >= (XPath 3.1, 3.7.2): true if any pair of atomized
 * values compares true */
static XP3_NOINLINE xp3Value *
evalGeneralComparison(xp3Eval *ev, const xp3AstNode *node) {
    xp3Value *left = evalExpr(ev, node->first);
    xp3Value *right = NULL;
    xp3Iter leftIter;
    xp3Item leftItem;
    int found;
    int result = 0;

    if (left != NULL)
        left = atomize(ev, left, node->first);
    if (left != NULL) {
        right = evalExpr(ev, node->last);
        if (right != NULL)
            right = atomize(ev, right, node->last);
    }
    if ((left == NULL) || (right == NULL)) {
        xp3ValueUnref(left);
        return(NULL);
    }
    /* No pairs: false, without walking the other side */
    if ((xp3ValueCount(left) == 0) || (xp3ValueCount(right) == 0)) {
        xp3ValueUnref(left);
        xp3ValueUnref(right);
        return(evalBoolean(ev, 0));
    }

    xp3IterInit(&leftIter, left);
    while ((result == 0) &&
           ((found = xp3IterNext(&leftIter, &leftItem)) != 0)) {
        xp3Iter rightIter;
        xp3Item rightItem;
        int more;

        if (found < 0) {
            evalNoMemory(ev);
            result = -1;
            break;
        }
        if (evalCount(ev, node) < 0) {
            xp3ItemUnref(leftItem);
            result = -1;
            break;
        }
        xp3IterInit(&rightIter, right);
        while ((result == 0) &&
               ((more = xp3IterNext(&rightIter, &rightItem)) != 0)) {
            if (more < 0) {
                evalNoMemory(ev);
                result = -1;
                break;
            }
            if (evalCount(ev, node) < 0) {
                xp3ItemUnref(rightItem);
                result = -1;
                break;
            }
            result = comparePair(ev, node, leftItem.u.atomic,
                                 rightItem.u.atomic);
            xp3ItemUnref(rightItem);
        }
        xp3ItemUnref(leftItem);
    }
    xp3ValueUnref(left);
    xp3ValueUnref(right);
    return((result < 0) ? NULL : evalBoolean(ev, result));
}

/*
 * The node of an operand of is, << or >>, which must be a single node
 * or empty (XPath 3.1, 3.7.3). Sets *node to NULL for empty. Returns 0
 * or -1.
 */
static int
evalNodeOperand(xp3Eval *ev, const xp3AstNode *expr, const char *name,
                xmlNodePtr *node) {
    xp3Value *value = evalExpr(ev, expr);
    xp3Item item;
    int ret = 0;

    *node = NULL;
    if (value == NULL)
        return(-1);
    if (xp3ValueCount(value) > 1) {
        evalError(ev, XP3_ERR_XPTY0004, expr, "the operand of %s is a "
                  "sequence of more than one item", name);
        ret = -1;
    } else if (xp3ValueCount(value) == 1) {
        if (xp3ValueItemAt(value, 0, &item) <= 0) {
            evalNoMemory(ev);
            ret = -1;
        } else {
            if (item.kind == XP3_ITEM_NODE) {
                *node = item.u.node;
            } else {
                evalError(ev, XP3_ERR_XPTY0004, expr, "the operand of %s "
                          "is not a node", name);
                ret = -1;
            }
            xp3ItemUnref(item);
        }
    }
    xp3ValueUnref(value);
    return(ret);
}

static xp3DocOrder *
evalOrder(xp3Eval *ev) {
    if (ev->order == NULL) {
        ev->order = xp3DocOrderNew();
        if (ev->order == NULL)
            evalNoMemory(ev);
    }
    return(ev->order);
}

/* is, <<, >> */
static XP3_NOINLINE xp3Value *
evalNodeComparison(xp3Eval *ev, const xp3AstNode *node) {
    const char *name = operatorName(node->op);
    xmlNodePtr left;
    xmlNodePtr right = NULL;
    xp3ErrCode err;
    int cmp;

    if ((evalNodeOperand(ev, node->first, name, &left) < 0) ||
        ((left != NULL) &&
         (evalNodeOperand(ev, node->last, name, &right) < 0)))
        return(NULL);
    if ((left == NULL) || (right == NULL))
        return(xp3ValueEmpty());
    if (node->op == XP3_OP_IS)
        return(evalBoolean(ev, left == right));
    if (evalOrder(ev) == NULL)
        return(NULL);
    err = xp3DocOrderCompare(ev->order, left, right, &cmp);
    if (err != XP3_ERR_OK) {
        evalNoMemory(ev);
        return(NULL);
    }
    return(evalBoolean(ev, (node->op == XP3_OP_PRECEDES) ? (cmp < 0) :
                                                            (cmp > 0)));
}

/*
 * Ranges and node sets
 */

/* An integer operand of to: empty, or one integer, an untyped value
 * cast to xs:integer (XPath 3.1, 3.4.1). Returns 0 or -1. */
static int
evalRangeBound(xp3Eval *ev, const xp3AstNode *expr, xp3Atomic **bound) {
    if (evalAtomic(ev, expr, "to", bound) < 0)
        return(-1);
    if (*bound == NULL)
        return(0);
    if ((*bound)->type == XP3_TYPE_UNTYPED_ATOMIC) {
        *bound = castUntyped(ev, *bound, XP3_TYPE_INTEGER, expr);
        return((*bound != NULL) ? 0 : -1);
    }
    if (!xp3TypeIsInteger((*bound)->type)) {
        evalError(ev, XP3_ERR_XPTY0004, expr, "the operand of to is an "
                  "xs:%s, not an integer", typeName((*bound)->type));
        xp3AtomicUnref(*bound);
        *bound = NULL;
        return(-1);
    }
    return(0);
}

/*
 * A range with a bound outside 64 bits, which ranges can't store: its
 * integers one by one, if there are no more than a sequence may have
 * (doc/DESIGN.md 4.1).
 */
static xp3Value *
expandRange(xp3Eval *ev, const xp3AstNode *node, const xp3Decimal *first,
            const xp3Decimal *last) {
    xp3SeqBuilder builder;
    xp3Decimal *one = xp3DecimalFromInt64(1);
    xp3Decimal *span = NULL;
    xp3Decimal *current = NULL;
    xp3ErrCode err;
    int64_t count;

    builderInit(ev, &builder);
    if (one == NULL) {
        evalNoMemory(ev);
        return(NULL);
    }
    err = xp3DecimalSub(last, first, &span);
    if (err != XP3_ERR_OK)
        goto error;
    if ((xp3DecimalToInt64(span, &count) < 0) ||
        ((uint64_t) count >= ev->maxItems)) {
        evalBuildError(ev, XP3_ERR_LIMIT, node);
        goto done;
    }
    err = xp3DecimalCopy(first, &current);
    while ((err == XP3_ERR_OK) && (count-- >= 0)) {
        xp3Decimal *copy;
        xp3Decimal *next;
        xp3Atomic *atomic;

        if (evalCount(ev, node) < 0)
            goto done;
        err = xp3DecimalCopy(current, &copy);
        if (err != XP3_ERR_OK)
            break;
        atomic = xp3AtomicNewDecimal(XP3_TYPE_INTEGER, copy);
        if (atomic == NULL) {
            err = XP3_ERR_NO_MEMORY;
            break;
        }
        err = xp3SeqBuilderAdd(&builder, xp3ItemFromAtomic(atomic));
        if (err != XP3_ERR_OK)
            break;
        err = xp3DecimalAdd(current, one, &next);
        if (err != XP3_ERR_OK)
            break;
        xp3DecimalFree(current);
        current = next;
    }

error:
    if (err != XP3_ERR_OK)
        evalBuildError(ev, err, node);
done:
    xp3DecimalFree(one);
    xp3DecimalFree(span);
    xp3DecimalFree(current);
    if (ev->err != NULL) {
        xp3SeqBuilderClear(&builder);
        return(NULL);
    }
    return(builderFinish(ev, &builder));
}

static XP3_NOINLINE xp3Value *
evalRange(xp3Eval *ev, const xp3AstNode *node) {
    xp3Atomic *first;
    xp3Atomic *last = NULL;
    xp3Value *result = NULL;
    int64_t from;
    int64_t to;

    if (evalRangeBound(ev, node->first, &first) < 0)
        return(NULL);
    if ((first != NULL) && (evalRangeBound(ev, node->last, &last) < 0)) {
        xp3AtomicUnref(first);
        return(NULL);
    }
    if ((first == NULL) || (last == NULL) ||
        (xp3DecimalCompare(first->u.dec, last->u.dec) > 0)) {
        result = xp3ValueEmpty();
    } else if ((xp3DecimalToInt64(first->u.dec, &from) < 0) ||
               (xp3DecimalToInt64(last->u.dec, &to) < 0)) {
        result = expandRange(ev, node, first->u.dec, last->u.dec);
    } else {
        xp3ErrCode err = xp3ValueRange(from, to, &result);

        if (err != XP3_ERR_OK) {
            result = NULL;
            if (err == XP3_ERR_LIMIT)
                evalError(ev, err, node, "the range is too long");
            else
                evalNoMemory(ev);
        }
    }
    xp3AtomicUnref(first);
    xp3AtomicUnref(last);
    return(result);
}

/* The nodes of an operand of union, intersect or except, in document
 * order without duplicates. Returns 0 or -1. */
static int
evalNodeSet(xp3Eval *ev, const xp3AstNode *expr, const char *name,
            xp3SeqBuilder *builder) {
    xp3Value *value = evalExpr(ev, expr);
    xp3ErrCode err;

    if (value == NULL)
        return(-1);
    if (!isAllNodes(value)) {
        evalError(ev, XP3_ERR_XPTY0004, expr, "an operand of %s contains "
                  "an item that is not a node", name);
        xp3ValueUnref(value);
        return(-1);
    }
    err = xp3SeqBuilderAddValue(builder, value);
    xp3ValueUnref(value);
    if (err == XP3_ERR_OK)
        err = evalSortNodes(ev, builder);
    if (err != XP3_ERR_OK) {
        if (err == XP3_ERR_NO_MEMORY)
            evalNoMemory(ev);
        else
            evalBuildError(ev, err, expr);
        return(-1);
    }
    return(0);
}

/* union, intersect, except (XPath 3.1, 3.4.2) */
static XP3_NOINLINE xp3Value *
evalSetOperation(xp3Eval *ev, const xp3AstNode *node) {
    const char *name = operatorName(node->op);
    xp3SeqBuilder left;
    xp3SeqBuilder right;
    size_t leftPos = 0;
    size_t rightPos = 0;
    size_t kept = 0;

    builderInit(ev, &left);
    builderInit(ev, &right);
    if ((evalNodeSet(ev, node->first, name, &left) < 0) ||
        (evalNodeSet(ev, node->last, name, &right) < 0))
        goto error;

    if (node->op == XP3_OP_UNION) {
        size_t i;

        /* The items move from right to left, so right keeps none */
        for (i = 0; i < right.count; i++) {
            xp3ErrCode err = xp3SeqBuilderAdd(&left, right.items[i]);

            if (err != XP3_ERR_OK) {
                for (i++; i < right.count; i++)
                    xp3ItemUnref(right.items[i]);
                right.count = 0;
                evalBuildError(ev, err, node);
                goto error;
            }
        }
        right.count = 0;
        xp3SeqBuilderClear(&right);
        if (evalSortNodes(ev, &left) != XP3_ERR_OK) {
            evalNoMemory(ev);
            goto error;
        }
        return(builderFinish(ev, &left));
    }

    /* Walk both in document order, keeping the left nodes that are in
     * the right operand (intersect) or not (except) */
    while (leftPos < left.count) {
        int cmp = 1;

        if (rightPos < right.count) {
            xp3ErrCode err = xp3DocOrderCompare(ev->order,
                                                left.items[leftPos].u.node,
                                                right.items[rightPos].u.node,
                                                &cmp);

            if (err != XP3_ERR_OK) {
                /* Keep the nodes kept and those not looked at, so
                 * that each is released once */
                while (leftPos < left.count)
                    left.items[kept++] = left.items[leftPos++];
                left.count = kept;
                evalNoMemory(ev);
                goto error;
            }
        } else {
            cmp = -1;
        }
        if (cmp > 0) {
            rightPos++;
            continue;
        }
        if ((cmp == 0) == (node->op == XP3_OP_INTERSECT))
            left.items[kept++] = left.items[leftPos];
        else
            xp3ItemUnref(left.items[leftPos]);
        leftPos++;
        if (cmp == 0)
            rightPos++;
    }
    left.count = kept;
    xp3SeqBuilderClear(&right);
    return(builderFinish(ev, &left));

error:
    xp3SeqBuilderClear(&left);
    xp3SeqBuilderClear(&right);
    return(NULL);
}

/*
 * Types
 */

/* Whether an atomic value is an instance of a type an ATOMIC_TYPE node
 * names: an atomic type, or the union xs:numeric */
static int
atomicMatches(const xp3Atomic *atomic, int type) {
    if (type == XP3_SCHEMA_NUMERIC)
        return(xp3TypeIsNumeric(atomic->type));
    if ((type < 0) || (type >= XP3_TYPE_COUNT))
        return(0);
    return(xp3TypeDerivesFrom(atomic->type, (xp3TypeId) type));
}

/*
 * Subtypes of sequence types (XPath 3.1, 2.5.6), which decide whether a
 * function item matches a typed function test: the types of its
 * signature against those of the test.
 */

static int
sigSubtype(const xp3SigType *a, const xp3SigType *b);

/* Whether a type allows the empty sequence */
static int
allowsEmpty(const xp3SigType *type) {
    return((type->type.kind == XP3_AST_EMPTY_SEQUENCE_TYPE) ||
           (type->type.occurrence == XP3_OCC_OPTIONAL) ||
           (type->type.occurrence == XP3_OCC_ZERO_OR_MORE));
}

/* Whether a type allows more than one item */
static int
allowsMany(const xp3SigType *type) {
    return((type->type.kind != XP3_AST_EMPTY_SEQUENCE_TYPE) &&
           ((type->type.occurrence == XP3_OCC_ZERO_OR_MORE) ||
            (type->type.occurrence == XP3_OCC_ONE_OR_MORE)));
}

/* Whether atomic or union type a derives from b (2.5.6.2, rule 1) */
static int
atomicSubtype(int a, int b) {
    int aAtomic = (a >= 0) && (a < XP3_TYPE_COUNT);

    if ((a == b) || (b == XP3_TYPE_ANY_ATOMIC))
        return(1);
    if (b == XP3_SCHEMA_NUMERIC)
        return(aAtomic && xp3TypeIsNumeric((xp3TypeId) a));
    if (!aAtomic || (b < 0) || (b >= XP3_TYPE_COUNT))
        return(0);
    return(xp3TypeDerivesFrom((xp3TypeId) a, (xp3TypeId) b));
}

static int
sameChildren(const xp3AstNode *a, const xp3AstNode *b);

/* Whether two nodes of the tree are written alike, children included */
static int
sameNode(const xp3AstNode *a, const xp3AstNode *b) {
    return((a->kind == b->kind) && (a->op == b->op) &&
           xmlStrEqual(a->uri, b->uri) && xmlStrEqual(a->text, b->text) &&
           sameChildren(a->first, b->first));
}

static int
sameChildren(const xp3AstNode *a, const xp3AstNode *b) {
    for (; (a != NULL) && (b != NULL); a = a->next, b = b->next) {
        if (!sameNode(a, b))
            return(0);
    }
    return((a == NULL) && (b == NULL));
}

/* Whether a kind test accepts every node of its kind: element(),
 * element(*), attribute(*), comment() and the like */
static int
kindTestIsAny(const xp3AstNode *test) {
    const xp3AstNode *name = test->first;

    if (test->text != NULL)
        return(0);
    if (name == NULL)
        return(1);
    return(((test->op == XP3_KIND_ELEMENT) ||
            (test->op == XP3_KIND_ATTRIBUTE)) &&
           (name->kind == XP3_AST_NAME_TEST) &&
           (name->op == XP3_NAMETEST_ANY) && (name->next == NULL));
}

/*
 * Kind tests (2.5.6.2): b is node(), or of the same kind as a and
 * accepts every node of it, or both are written alike. Tests that
 * differ only in names and annotations that b's include, such as
 * element(a, xs:integer) and element(a, xs:decimal), are not compared
 * further.
 */
static int
kindSubtype(const xp3SigType *a, const xp3SigType *b) {
    if (a->type.kind != XP3_AST_KIND_TEST)
        return(0);
    if (b->type.type == XP3_KIND_ANY)
        return(1);
    if (a->type.type != b->type.type)
        return(0);
    if ((b->node == NULL) || kindTestIsAny(b->node))
        return(1);
    return((a->node != NULL) && sameNode(a->node, b->node));
}

/* Two typed function tests (2.5.6.2): the same arity, parameter types
 * contravariant and the result type covariant */
static int
functionTestSubtype(const xp3AstNode *a, const xp3AstNode *b) {
    const xp3AstNode *paramA;
    const xp3AstNode *paramB;
    xp3SigType typeA;
    xp3SigType typeB;

    if (xp3AstChildCount(a) != xp3AstChildCount(b))
        return(0);
    for (paramA = a->first, paramB = b->first; paramA->next != NULL;
         paramA = paramA->next, paramB = paramB->next) {
        xp3SigTypeFromTree(paramA, &typeA);
        xp3SigTypeFromTree(paramB, &typeB);
        if (!sigSubtype(&typeB, &typeA))
            return(0);
    }
    xp3SigTypeFromTree(a->last, &typeA);
    xp3SigTypeFromTree(b->last, &typeB);
    return(sigSubtype(&typeA, &typeB));
}

/* Whether a map or array test is map(*) or array(*): not typed, or
 * from the function table, which keeps no detail */
static int
isAnyTest(const xp3SigType *test) {
    return((test->node == NULL) || (test->node->op == 0));
}

/*
 * A map or array test as the function it is (2.5.6.2): map(K, V) is a
 * function(xs:anyAtomicType) as V?, array(X) a function(xs:integer) as
 * X, and map(*) and array(*) return item()*.
 */
static void
containerSignature(const xp3SigType *test, xp3SigType *param,
                   xp3SigType *result) {
    param->type.kind = XP3_AST_ATOMIC_TYPE;
    param->type.type = (test->type.kind == XP3_AST_MAP_TEST) ?
                       XP3_TYPE_ANY_ATOMIC : XP3_TYPE_INTEGER;
    param->type.occurrence = XP3_OCC_ONE;
    param->node = NULL;
    param->expr = NULL;
    if (isAnyTest(test)) {
        result->type.kind = XP3_AST_ANY_ITEM_TYPE;
        result->type.type = 0;
        result->type.occurrence = XP3_OCC_ZERO_OR_MORE;
        result->node = NULL;
        result->expr = NULL;
        return;
    }
    xp3SigTypeFromTree(test->node->last, result);
    if (test->type.kind != XP3_AST_MAP_TEST)
        return;
    /* V?: a key that isn't there gives the empty sequence */
    if (result->type.occurrence == XP3_OCC_ONE)
        result->type.occurrence = XP3_OCC_OPTIONAL;
    else if (result->type.occurrence == XP3_OCC_ONE_OR_MORE)
        result->type.occurrence = XP3_OCC_ZERO_OR_MORE;
}

/* A map or array test a against a typed function test b, which it is
 * a subtype of if its signature as a function is */
static int
containerFunctionSubtype(const xp3SigType *a, const xp3AstNode *b) {
    xp3SigType paramA;
    xp3SigType resultA;
    xp3SigType typeB;

    if (xp3AstChildCount(b) != 2)
        return(0);
    containerSignature(a, &paramA, &resultA);
    xp3SigTypeFromTree(b->first, &typeB);
    if (!sigSubtype(&typeB, &paramA))
        return(0);
    xp3SigTypeFromTree(b->last, &typeB);
    return(sigSubtype(&resultA, &typeB));
}

/* Function, map and array tests against a function test b (2.5.6.2).
 * A function test of the function table has no detail and counts as
 * function(*). */
static int
functionSubtype(const xp3SigType *a, const xp3SigType *b) {
    int aIsContainer = (a->type.kind == XP3_AST_MAP_TEST) ||
                       (a->type.kind == XP3_AST_ARRAY_TEST);

    if ((b->node == NULL) || (b->node->op == 0))
        return(aIsContainer || (a->type.kind == XP3_AST_FUNCTION_TEST));
    if (aIsContainer)
        return(containerFunctionSubtype(a, b->node));
    if ((a->type.kind != XP3_AST_FUNCTION_TEST) || (a->node == NULL) ||
        (a->node->op == 0))
        return(0);
    return(functionTestSubtype(a->node, b->node));
}

/* Map and array tests against one of the same kind (2.5.6.2): the key
 * types derive, and the value or member types are subtypes */
static int
containerSubtype(const xp3SigType *a, const xp3SigType *b) {
    xp3SigType typeA;
    xp3SigType typeB;

    if (a->type.kind != b->type.kind)
        return(0);
    if (isAnyTest(b))
        return(1);
    if (isAnyTest(a))
        return(0);
    if ((a->type.kind == XP3_AST_MAP_TEST) &&
        !atomicSubtype(a->node->first->op, b->node->first->op))
        return(0);
    xp3SigTypeFromTree(a->node->last, &typeA);
    xp3SigTypeFromTree(b->node->last, &typeB);
    return(sigSubtype(&typeA, &typeB));
}

/* subtype-itemtype(a, b) (2.5.6.2), for the item types of two types
 * that are not empty-sequence() */
static int
itemSubtype(const xp3SigType *a, const xp3SigType *b) {
    switch (b->type.kind) {
        case XP3_AST_ANY_ITEM_TYPE:
            return(1);
        case XP3_AST_ATOMIC_TYPE:
            return((a->type.kind == XP3_AST_ATOMIC_TYPE) &&
                   atomicSubtype(a->type.type, b->type.type));
        case XP3_AST_KIND_TEST:
            return(kindSubtype(a, b));
        case XP3_AST_FUNCTION_TEST:
            return(functionSubtype(a, b));
        case XP3_AST_MAP_TEST:
        case XP3_AST_ARRAY_TEST:
            return(containerSubtype(a, b));
        default:
            return(0);
    }
}

/* Whether a type is xs:error, a union without members, with any
 * occurrence indicator */
static int
isErrorType(const xp3SigType *type) {
    return((type->type.kind == XP3_AST_ATOMIC_TYPE) &&
           (type->type.type == XP3_SCHEMA_ERROR));
}

/*
 * subtype(a, b) (2.5.6.1): every value of type a is one of type b.
 * xs:error has no values, so xs:error and xs:error+ are subtypes of
 * every type, and xs:error? and xs:error* are treated as
 * empty-sequence(), on either side.
 */
static int
sigSubtype(const xp3SigType *a, const xp3SigType *b) {
    if (isErrorType(a) && !allowsEmpty(a))
        return(1);
    if ((a->type.kind == XP3_AST_EMPTY_SEQUENCE_TYPE) || isErrorType(a))
        return(allowsEmpty(b));
    if ((b->type.kind == XP3_AST_EMPTY_SEQUENCE_TYPE) || isErrorType(b))
        return(0);
    if ((allowsEmpty(a) && !allowsEmpty(b)) ||
        (allowsMany(a) && !allowsMany(b)))
        return(0);
    return(itemSubtype(a, b));
}

/*
 * Whether a function item matches a typed function test (XPath 3.1,
 * 2.5.5.7): its signature is a subtype of the test's (2.5.6.2), the
 * rule of 3.1, which serves 3.0 as well. A different arity never
 * matches.
 */
static int
functionMatches(const xp3FuncItem *func, const xp3AstNode *test) {
    const xp3AstNode *param;
    xp3SigType expected;
    xp3SigType actual;
    int i = 0;

    if ((int) xp3AstChildCount(test) - 1 != func->arity)
        return(0);
    for (param = test->first; param->next != NULL; param = param->next) {
        xp3SigTypeFromTree(param, &expected);
        xp3FuncItemParamType(func, i++, &actual);
        if (!sigSubtype(&expected, &actual))
            return(0);
    }
    xp3SigTypeFromTree(test->last, &expected);
    xp3FuncItemResultType(func, &actual);
    return(sigSubtype(&actual, &expected));
}

static int
sequenceMatches(xp3Eval *ev, const xp3Value *value,
                const xp3AstNode *seqType, const xp3AstNode *node);

/*
 * Whether every value of a map matches a sequence type, and with keys
 * if keyType isn't negative, every key the atomic type keyType names.
 * Each entry counts a step, and the map a level of the depth, as type
 * matching recurses through nested maps (D88). Returns 0 or 1, or -1
 * on error.
 */
static int
mapEntriesMatch(xp3Eval *ev, const xp3Map *map, int keyType,
                const xp3AstNode *valueType, const xp3AstNode *node) {
    xp3MapIter iter;
    xp3Atomic *key;
    xp3Value *value;
    int ret = 1;

    if (enterCall(ev, node) < 0)
        return(-1);
    xp3MapIterInit(&iter, map);
    while ((ret == 1) && (xp3MapIterNext(&iter, &key, &value) > 0)) {
        if (evalCount(ev, node) < 0)
            ret = -1;
        else if ((keyType >= 0) && !atomicMatches(key, keyType))
            ret = 0;
        else
            ret = sequenceMatches(ev, value, valueType, node);
    }
    ev->depth--;
    return(ret);
}

/*
 * Whether a map matches a map test (XPath 3.1, 2.5.5.8): map(*) every
 * map, map(K, V) one whose keys are all instances of K and whose
 * values are all instances of V, so the empty map matches every map
 * test. Values are matched, never converted. Returns 0 or 1, or -1 on
 * error.
 */
static int
mapMatches(xp3Eval *ev, const xp3Map *map, const xp3AstNode *test,
           const xp3AstNode *node) {
    if (test->op == 0)
        return(1);
    return(mapEntriesMatch(ev, map, test->first->op, test->last, node));
}

/*
 * Whether a map matches a typed function test (2.5.5.7). As a
 * function, a map has the signature function(xs:anyAtomicType) as V?
 * for the type V of its values (2.5.5.8), so it matches one of arity
 * 1 whose parameter type is a subtype of xs:anyAtomicType, and whose
 * result type allows the empty sequence and has every value of the
 * map as an instance. Returns 0 or 1, or -1 on error.
 */
static int
mapMatchesFunction(xp3Eval *ev, const xp3Map *map, const xp3AstNode *test,
                   const xp3AstNode *node) {
    xp3SigType expected;
    xp3SigType param;

    if (xp3AstChildCount(test) != 2)
        return(0);
    param.type.kind = XP3_AST_ATOMIC_TYPE;
    param.type.type = XP3_TYPE_ANY_ATOMIC;
    param.type.occurrence = XP3_OCC_ONE;
    param.node = NULL;
    param.expr = NULL;
    xp3SigTypeFromTree(test->first, &expected);
    if (!sigSubtype(&expected, &param))
        return(0);
    xp3SigTypeFromTree(test->last, &expected);
    if (!allowsEmpty(&expected))
        return(0);
    return(mapEntriesMatch(ev, map, -1, test->last, node));
}

/*
 * Whether every member of an array matches a sequence type. Each
 * member counts a step, and the array a level of the depth, as type
 * matching recurses through nested arrays (D92). Returns 0 or 1, or -1
 * on error.
 */
static int
arrayMembersMatch(xp3Eval *ev, const xp3Array *array,
                  const xp3AstNode *memberType, const xp3AstNode *node) {
    size_t i;
    int ret = 1;

    if (enterCall(ev, node) < 0)
        return(-1);
    for (i = 0; (ret == 1) && (i < array->size); i++) {
        if (evalCount(ev, node) < 0)
            ret = -1;
        else
            ret = sequenceMatches(ev, array->members[i], memberType, node);
    }
    ev->depth--;
    return(ret);
}

/*
 * Whether an array matches an array test (XPath 3.1, 2.5.5.9):
 * array(*) every array, array(T) one whose members are all instances
 * of T, so the empty array matches every array test. Members are
 * matched, never converted. Returns 0 or 1, or -1 on error.
 */
static int
arrayMatches(xp3Eval *ev, const xp3Array *array, const xp3AstNode *test,
             const xp3AstNode *node) {
    if (test->op == 0)
        return(1);
    return(arrayMembersMatch(ev, array, test->first, node));
}

/*
 * Whether an array matches a typed function test (2.5.5.7). As a
 * function, an array has the signature function(xs:integer) as T for
 * the type T of its members (2.5.5.9), so it matches one of arity 1
 * whose parameter type is a subtype of xs:integer, and whose result
 * type has every member as an instance. Unlike for a map, the result
 * type need not allow the empty sequence: a position outside the
 * array is an error, not (). Returns 0 or 1, or -1 on error.
 */
static int
arrayMatchesFunction(xp3Eval *ev, const xp3Array *array,
                     const xp3AstNode *test, const xp3AstNode *node) {
    xp3SigType expected;
    xp3SigType param;

    if (xp3AstChildCount(test) != 2)
        return(0);
    param.type.kind = XP3_AST_ATOMIC_TYPE;
    param.type.type = XP3_TYPE_INTEGER;
    param.type.occurrence = XP3_OCC_ONE;
    param.node = NULL;
    param.expr = NULL;
    xp3SigTypeFromTree(test->first, &expected);
    if (!sigSubtype(&expected, &param))
        return(0);
    return(arrayMembersMatch(ev, array, test->last, node));
}

/* Whether an item matches an item type (XPath 3.1, 2.5.5.2). Returns 0
 * or 1, or -1 on error. */
static int
itemMatches(xp3Eval *ev, xp3Item item, const xp3AstNode *type,
            const xp3AstNode *node) {
    switch (type->kind) {
        case XP3_AST_ANY_ITEM_TYPE:
            return(1);
        case XP3_AST_ATOMIC_TYPE:
            return((item.kind == XP3_ITEM_ATOMIC) &&
                   atomicMatches(item.u.atomic, type->op));
        case XP3_AST_KIND_TEST:
            return((item.kind == XP3_ITEM_NODE) &&
                   matchesKind(type, item.u.node));
        case XP3_AST_FUNCTION_TEST:
            /* function(*) matches maps and arrays too, which are
             * functions */
            if (type->op == 0)
                return((item.kind == XP3_ITEM_FUNCTION) ||
                       (item.kind == XP3_ITEM_MAP) ||
                       (item.kind == XP3_ITEM_ARRAY));
            if (item.kind == XP3_ITEM_MAP)
                return(mapMatchesFunction(ev, item.u.map, type, node));
            if (item.kind == XP3_ITEM_ARRAY)
                return(arrayMatchesFunction(ev, item.u.array, type, node));
            return((item.kind == XP3_ITEM_FUNCTION) &&
                   functionMatches(item.u.function, type));
        case XP3_AST_MAP_TEST:
            if (item.kind != XP3_ITEM_MAP)
                return(0);
            return(mapMatches(ev, item.u.map, type, node));
        case XP3_AST_ARRAY_TEST:
            if (item.kind != XP3_ITEM_ARRAY)
                return(0);
            return(arrayMatches(ev, item.u.array, type, node));
        default:
            return(0);
    }
}

/*
 * Whether a sequence matches a sequence type (XPath 3.1, 2.5.5): its
 * length fits the occurrence indicator and every item the item type.
 * Returns 0 or 1, or -1 on error.
 */
static int
sequenceMatches(xp3Eval *ev, const xp3Value *value,
                const xp3AstNode *seqType, const xp3AstNode *node) {
    uint64_t count = xp3ValueCount(value);
    xp3Iter iter;
    xp3Item item;
    int found;
    int ret = 1;

    if (seqType->kind == XP3_AST_EMPTY_SEQUENCE_TYPE)
        return(count == 0);
    switch (seqType->op) {
        case XP3_OCC_ONE:
            if (count != 1)
                return(0);
            break;
        case XP3_OCC_OPTIONAL:
            if (count > 1)
                return(0);
            break;
        case XP3_OCC_ONE_OR_MORE:
            if (count == 0)
                return(0);
            break;
        default:
            break;
    }
    /* A range holds integers only: its first item stands for all */
    if (value->shape == XP3_SEQ_RANGE) {
        found = xp3ValueItemAt(value, 0, &item);
        if (found < 0) {
            evalNoMemory(ev);
            return(-1);
        }
        ret = itemMatches(ev, item, seqType->first, node);
        xp3ItemUnref(item);
        return(ret);
    }
    xp3IterInit(&iter, value);
    while ((ret == 1) && ((found = xp3IterNext(&iter, &item)) != 0)) {
        if (found < 0) {
            evalNoMemory(ev);
            return(-1);
        }
        if (evalCount(ev, node) < 0) {
            xp3ItemUnref(item);
            return(-1);
        }
        ret = itemMatches(ev, item, seqType->first, node);
        xp3ItemUnref(item);
    }
    return(ret);
}

/* instance of (XPath 3.1, 3.14.1) */
static XP3_NOINLINE xp3Value *
evalInstanceOf(xp3Eval *ev, const xp3AstNode *node) {
    xp3Value *value = evalExpr(ev, node->first);
    int result;

    if (value == NULL)
        return(NULL);
    result = sequenceMatches(ev, value, node->last, node);
    xp3ValueUnref(value);
    return((result < 0) ? NULL : evalBoolean(ev, result));
}

/* treat as (XPath 3.1, 3.14.5): the value, if it matches the type */
static XP3_NOINLINE xp3Value *
evalTreatAs(xp3Eval *ev, const xp3AstNode *node) {
    xp3Value *value = evalExpr(ev, node->first);
    int result;

    if (value == NULL)
        return(NULL);
    result = sequenceMatches(ev, value, node->last, node);
    if (result == 1)
        return(value);
    if (result == 0)
        evalError(ev, XP3_ERR_XPDY0050, node, "the value does not match "
                  "the type of treat as");
    xp3ValueUnref(value);
    return(NULL);
}

/*
 * Cast one atomic value to the target of a cast: an atomic type, the
 * union xs:numeric, xs:error, or a list type (F&O 3.1, 19.3.5 and
 * 19.3.6). Adds the result to builder. Returns an error code; the
 * caller decides what it means.
 */
static xp3ErrCode
castToTarget(const xp3Atomic *value, int target, xp3SeqBuilder *builder) {
    xp3Atomic *result = NULL;
    xp3ErrCode err;

    switch (target) {
        case XP3_SCHEMA_NUMERIC: {
            static const xp3TypeId members[] = {
                XP3_TYPE_DOUBLE, XP3_TYPE_FLOAT, XP3_TYPE_DECIMAL
            };
            size_t i;

            if (xp3TypeIsNumeric(value->type))
                return(xp3SeqBuilderAdd(builder, xp3ItemRef(
                    xp3ItemFromAtomic((xp3Atomic *) value))));
            err = XP3_ERR_FORG0001;
            for (i = 0; i < sizeof(members) / sizeof(members[0]); i++) {
                err = xp3CastAtomic(value, members[i], &result);
                if ((err != XP3_ERR_FORG0001) && (err != XP3_ERR_XPTY0004))
                    break;
            }
            break;
        }
        case XP3_SCHEMA_ERROR:
            return(XP3_ERR_FORG0001);
        case XP3_SCHEMA_NMTOKENS:
        case XP3_SCHEMA_IDREFS:
        case XP3_SCHEMA_ENTITIES: {
            xp3TypeId itemType = (target == XP3_SCHEMA_NMTOKENS) ?
                                 XP3_TYPE_NMTOKEN :
                                 (target == XP3_SCHEMA_IDREFS) ?
                                 XP3_TYPE_IDREF : XP3_TYPE_ENTITY;
            const xmlChar *cur;
            size_t tokens = 0;

            if (!xp3TypeDerivesFrom(value->type, XP3_TYPE_STRING) &&
                (value->type != XP3_TYPE_UNTYPED_ATOMIC))
                return(XP3_ERR_XPTY0004);
            for (cur = value->u.str; *cur != 0;) {
                const xmlChar *end;
                xp3Atomic *token;
                xp3Atomic *typed;

                while ((*cur == ' ') || (*cur == '\t') || (*cur == '\n') ||
                       (*cur == '\r'))
                    cur++;
                if (*cur == 0)
                    break;
                for (end = cur; (*end != 0) && (*end != ' ') &&
                                (*end != '\t') && (*end != '\n') &&
                                (*end != '\r'); end++)
                    ;
                token = xp3AtomicNewString(XP3_TYPE_STRING, cur,
                                           (size_t) (end - cur));
                if (token == NULL)
                    return(XP3_ERR_NO_MEMORY);
                err = xp3CastAtomic(token, itemType, &typed);
                xp3AtomicUnref(token);
                if (err != XP3_ERR_OK)
                    return(err);
                err = xp3SeqBuilderAdd(builder, xp3ItemFromAtomic(typed));
                if (err != XP3_ERR_OK)
                    return(err);
                tokens++;
                cur = end;
            }
            /* List types have at least one item */
            return((tokens > 0) ? XP3_ERR_OK : XP3_ERR_FORG0001);
        }
        default:
            err = xp3CastAtomic(value, (xp3TypeId) target, &result);
            break;
    }
    if (err != XP3_ERR_OK)
        return(err);
    return(xp3SeqBuilderAdd(builder, xp3ItemFromAtomic(result)));
}

/*
 * cast as and castable as of the atomized operand, which is consumed.
 * Not inlined into evalCast(), so that its buffers are not on the
 * stack while the operand is evaluated.
 */
static XP3_NOINLINE xp3Value *
castValue(xp3Eval *ev, const xp3AstNode *node, xp3Value *value) {
    int castable = (node->kind == XP3_AST_CASTABLE_AS);
    const xp3AstNode *seqType = node->last;
    const xp3AstNode *target = seqType->first;
    int optional = (seqType->op == XP3_OCC_OPTIONAL);
    char name[XP3_NAME_BUF];
    xp3SeqBuilder builder;
    xp3Item item;
    xp3ErrCode err;

    if (xp3ValueCount(value) != 1) {
        int empty = (xp3ValueCount(value) == 0);

        xp3ValueUnref(value);
        if (castable)
            return(evalBoolean(ev, empty && optional));
        if (empty && optional)
            return(xp3ValueEmpty());
        evalError(ev, XP3_ERR_XPTY0004, node->first, "%s can't be cast "
                  "to %s", empty ? "the empty sequence" :
                  "a sequence of more than one item",
                  displayName(target, name, sizeof(name)));
        return(NULL);
    }
    if (xp3ValueItemAt(value, 0, &item) <= 0) {
        xp3ValueUnref(value);
        evalNoMemory(ev);
        return(NULL);
    }
    xp3ValueUnref(value);

    if (castSteps(ev, node, item.u.atomic, (xp3TypeId) target->op) < 0) {
        xp3ItemUnref(item);
        return(NULL);
    }
    builderInit(ev, &builder);
    if (isStringToQName(item.u.atomic->type, target->op)) {
        int literal = ((node->flags & XP3_AST_LITERAL_OPERAND) != 0);
        xp3Atomic *qname;

        err = castStringToQName(ev, item.u.atomic, literal, &qname);
        if (err == XP3_ERR_OK)
            err = xp3SeqBuilderAdd(&builder, xp3ItemFromAtomic(qname));
    } else {
        err = castToTarget(item.u.atomic, target->op, &builder);
    }
    if (castable && ((err == XP3_ERR_OK) || (err == XP3_ERR_FORG0001) ||
                     (err == XP3_ERR_XPTY0004) || (err == XP3_ERR_FOCA0001) ||
                     (err == XP3_ERR_FOCA0002) || (err == XP3_ERR_FOCA0003) ||
                     (err == XP3_ERR_FODT0001) || (err == XP3_ERR_FODT0002) ||
                     (err == XP3_ERR_FONS0004))) {
        xp3SeqBuilderClear(&builder);
        xp3ItemUnref(item);
        return(evalBoolean(ev, err == XP3_ERR_OK));
    }
    switch (err) {
        case XP3_ERR_OK:
            break;
        case XP3_ERR_FORG0001:
            if (xp3TypeRepresentation(item.u.atomic->type) == XP3_REP_STRING)
                evalError(ev, err, node, "\"%.40s\" is not a valid %s",
                          (const char *) item.u.atomic->u.str,
                          displayName(target, name, sizeof(name)));
            else
                evalError(ev, err, node, "the xs:%s value is out of the "
                          "range of %s", typeName(item.u.atomic->type),
                          displayName(target, name, sizeof(name)));
            break;
        case XP3_ERR_XPTY0004:
            if (isStringToQName(item.u.atomic->type, target->op))
                evalError(ev, err, node, "XPath 2.0 casts only a string "
                          "literal to %s",
                          displayName(target, name, sizeof(name)));
            else
                evalError(ev, err, node, "xs:%s can't be cast to %s",
                          typeName(item.u.atomic->type),
                          displayName(target, name, sizeof(name)));
            break;
        case XP3_ERR_FONS0004:
            evalError(ev, err, node, "the prefix of \"%.40s\" is not bound "
                      "in the static context",
                      (const char *) item.u.atomic->u.str);
            break;
        case XP3_ERR_FOCA0001:
        case XP3_ERR_FOCA0003:
            evalError(ev, err, node, "the value is too large for %s",
                      displayName(target, name, sizeof(name)));
            break;
        case XP3_ERR_FOCA0002:
            evalError(ev, err, node, "NaN and infinity can't be cast to %s",
                      displayName(target, name, sizeof(name)));
            break;
        case XP3_ERR_FODT0001:
            evalError(ev, err, node, "the year is beyond the range of %s, "
                      "-2147483647 to 2147483647",
                      displayName(target, name, sizeof(name)));
            break;
        case XP3_ERR_FODT0002:
            evalError(ev, err, node, "the duration is too long for %s",
                      displayName(target, name, sizeof(name)));
            break;
        case XP3_ERR_UNSUPPORTED:
            evalError(ev, err, node, "casting xs:%s to %s is not "
                      "implemented yet", typeName(item.u.atomic->type),
                      displayName(target, name, sizeof(name)));
            break;
        default:
            evalBuildError(ev, err, node);
            break;
    }
    xp3ItemUnref(item);
    if (err != XP3_ERR_OK) {
        xp3SeqBuilderClear(&builder);
        return(NULL);
    }
    return(builderFinish(ev, &builder));
}

/*
 * cast as and castable as (XPath 3.1, 3.14.2 and 3.14.3). For cast,
 * the result or an error; for castable, true or false.
 */
static XP3_NOINLINE xp3Value *
evalCast(xp3Eval *ev, const xp3AstNode *node) {
    xp3Value *value;

    value = evalExpr(ev, node->first);
    if (value != NULL)
        value = atomize(ev, value, node->first);
    if (value == NULL)
        return(NULL);
    return(castValue(ev, node, value));
}

/*
 * String concatenation and simple map
 */

/* The operand of || as a string: the empty string for the empty
 * sequence, as fn:concat converts its arguments. Returns NULL on
 * error. */
static xmlChar *
concatOperand(xp3Eval *ev, const xp3AstNode *expr) {
    xp3Atomic *atomic;
    xmlChar *str;

    if (evalAtomic(ev, expr, "||", &atomic) < 0)
        return(NULL);
    if (atomic != NULL)
        str = xp3AtomicToString(atomic);
    else
        str = xmlStrdup(BAD_CAST "");
    xp3AtomicUnref(atomic);
    if (str == NULL)
        evalNoMemory(ev);
    return(str);
}

/* E1 || E2 (XPath 3.1, 3.6): the same as fn:concat(E1, E2) */
static XP3_NOINLINE xp3Value *
evalConcat(xp3Eval *ev, const xp3AstNode *node) {
    xmlChar *left = concatOperand(ev, node->first);
    xmlChar *right = NULL;
    xp3Atomic *atomic = NULL;
    size_t leftLen;
    size_t rightLen;
    xmlChar *str;

    if (left != NULL)
        right = concatOperand(ev, node->last);
    if (right == NULL) {
        xmlFree(left);
        return(NULL);
    }
    leftLen = strlen((const char *) left);
    rightLen = strlen((const char *) right);
    if (rightLen > INT32_MAX - leftLen) {
        evalError(ev, XP3_ERR_LIMIT, node, "the result of || would be "
                  "longer than 2 GB");
    } else if ((ev->maxBytes > 0) && (leftLen + rightLen > ev->maxBytes)) {
        /* Checked before it is built, as fn:concat does */
        evalError(ev, XP3_ERR_LIMIT, node, "a value would have more than "
                  "%lu bytes", (unsigned long) ev->maxBytes);
    } else if (evalSteps(ev, node, (leftLen + rightLen) /
                                   XP3_BYTES_PER_STEP) == 0) {
        str = xmlRealloc(left, leftLen + rightLen + 1);
        if (str != NULL) {
            left = str;
            memcpy(left + leftLen, right, rightLen + 1);
            atomic = xp3AtomicNewString(XP3_TYPE_STRING, left,
                                        leftLen + rightLen);
        }
        if (atomic == NULL)
            evalNoMemory(ev);
    }
    xmlFree(left);
    xmlFree(right);
    if (atomic == NULL)
        return(NULL);
    return(evalSingle(ev, xp3ItemFromAtomic(atomic)));
}

/*
 * E1 ! E2 (XPath 3.1, 3.15): E2 for each item of E1 as the context
 * item, with its position and size, and the results in that order,
 * neither sorted nor without duplicates.
 */
static XP3_NOINLINE xp3Value *
evalSimpleMap(xp3Eval *ev, const xp3AstNode *node) {
    xp3Value *input = evalExpr(ev, node->first);
    xp3Focus saved = ev->focus;
    xp3SeqBuilder builder;
    xp3Iter iter;
    xp3Item item;
    uint64_t size;
    int found;

    if (input == NULL)
        return(NULL);
    size = xp3ValueCount(input);
    builderInit(ev, &builder);
    xp3IterInit(&iter, input);
    while ((found = xp3IterNext(&iter, &item)) > 0) {
        xp3Value *value;
        xp3ErrCode err;

        ev->focus.item = item;
        ev->focus.present = 1;
        ev->focus.position = iter.pos;
        ev->focus.size = size;
        value = evalExpr(ev, node->last);
        ev->focus = saved;
        xp3ItemUnref(item);
        if (value == NULL)
            goto error;
        err = xp3SeqBuilderAddValue(&builder, value);
        xp3ValueUnref(value);
        if (err != XP3_ERR_OK) {
            evalBuildError(ev, err, node);
            goto error;
        }
    }
    if (found < 0) {
        evalNoMemory(ev);
        goto error;
    }
    xp3ValueUnref(input);
    return(builderFinish(ev, &builder));

error:
    xp3SeqBuilderClear(&builder);
    xp3ValueUnref(input);
    return(NULL);
}

/*
 * Function calls
 */

/* Arguments of most calls fit here, without an allocation */
#define XP3_CALL_ARGS 8

/* A call being evaluated, as the implementations see it (xp3func.h) */
struct _xp3FuncCall {
    xp3Eval *ev;
    const xp3AstNode *node;     /* where errors are reported: the call,
                                 * or NULL for xp3CallFunction() */
    const xp3FuncItem *func;    /* the function item called, or NULL for
                                 * a static call, which node is */
};

/* The call of an extension function, as its implementation sees it
 * through the public API */
struct _xp3FunctionCall {
    xp3FuncCall base;
};

/* The name of a parameter type, for messages */
static const char *
paramTypeName(const xp3FuncType *type) {
    switch (type->kind) {
        case XP3_AST_ATOMIC_TYPE:
            if (type->type == XP3_SCHEMA_NUMERIC)
                return("numeric");
            return(typeName((xp3TypeId) type->type));
        case XP3_AST_KIND_TEST:
            if (type->type == XP3_KIND_ELEMENT)
                return("element()");
            if (type->type == XP3_KIND_DOCUMENT)
                return("document-node()");
            return("node()");
        case XP3_AST_FUNCTION_TEST:
            return("function(*)");
        case XP3_AST_MAP_TEST:
            return("map(*)");
        case XP3_AST_ARRAY_TEST:
            return("array(*)");
        case XP3_AST_EMPTY_SEQUENCE_TYPE:
            return("empty-sequence()");
        default:
            return("item()");
    }
}

/* Whether a node kind matches the kind test of a parameter type */
static int
paramKindMatches(xp3NodeKind kind, int test) {
    switch (test) {
        case XP3_KIND_ANY:
            return(1);
        case XP3_KIND_DOCUMENT:
            return(kind == XP3_NODE_DOCUMENT);
        case XP3_KIND_ELEMENT:
            return(kind == XP3_NODE_ELEMENT);
        case XP3_KIND_ATTRIBUTE:
            return(kind == XP3_NODE_ATTRIBUTE);
        case XP3_KIND_TEXT:
            return(kind == XP3_NODE_TEXT);
        case XP3_KIND_COMMENT:
            return(kind == XP3_NODE_COMMENT);
        case XP3_KIND_PI:
            return(kind == XP3_NODE_PI);
        default:
            return(0);
    }
}

/* Whether an item matches the item type of a parameter type */
static int
paramItemMatches(xp3Item item, const xp3FuncType *type) {
    switch (type->kind) {
        case XP3_AST_ANY_ITEM_TYPE:
            return(1);
        case XP3_AST_ATOMIC_TYPE:
            return((item.kind == XP3_ITEM_ATOMIC) &&
                   atomicMatches(item.u.atomic, type->type));
        case XP3_AST_KIND_TEST:
            return((item.kind == XP3_ITEM_NODE) &&
                   paramKindMatches(xp3NodeGetKind(item.u.node),
                                    type->type));
        case XP3_AST_FUNCTION_TEST:
            /* Maps and arrays are functions */
            return((item.kind == XP3_ITEM_FUNCTION) ||
                   (item.kind == XP3_ITEM_MAP) ||
                   (item.kind == XP3_ITEM_ARRAY));
        case XP3_AST_MAP_TEST:
            return(item.kind == XP3_ITEM_MAP);
        case XP3_AST_ARRAY_TEST:
            return(item.kind == XP3_ITEM_ARRAY);
        default:
            return(0);
    }
}

/* The occurrence indicator of a parameter type, for messages */
static const char *
occurrenceIndicator(const xp3FuncType *type) {
    switch (type->occurrence) {
        case XP3_OCC_OPTIONAL:
            return("?");
        case XP3_OCC_ZERO_OR_MORE:
            return("*");
        case XP3_OCC_ONE_OR_MORE:
            return("+");
        default:
            return("");
    }
}

/* What is wrong with the length of a value for an occurrence
 * indicator, for messages, or NULL if nothing */
static const char *
occurrenceProblem(uint64_t count, xp3Occurrence occurrence) {
    if ((count == 0) && ((occurrence == XP3_OCC_ONE) ||
                         (occurrence == XP3_OCC_ONE_OR_MORE)))
        return("is the empty sequence");
    if ((count > 1) && ((occurrence == XP3_OCC_ONE) ||
                        (occurrence == XP3_OCC_OPTIONAL)))
        return("is a sequence of more than one item");
    return(NULL);
}

/* What is wrong with an item that doesn't match a type that is not
 * atomic, for messages */
static const char *
itemProblem(xp3Item item) {
    if (item.kind == XP3_ITEM_NODE)
        return("has a node of another kind");
    if (item.kind == XP3_ITEM_ATOMIC)
        return("has an atomic value");
    if (item.kind == XP3_ITEM_MAP)
        return("has a map");
    if (item.kind == XP3_ITEM_ARRAY)
        return("has an array");
    return("has a function item");
}

/* The name of a function item, for messages: "fn:substring#2",
 * "anonymous function#2", "a map" or "an array". A coerced function is
 * named after its original, as fn:function-name names it, so a coerced
 * map or array is "a map" or "an array". */
static const char *
funcItemName(const xp3FuncItem *func, char *buf, size_t size) {
    const xp3FuncItem *original = func;
    const xmlChar *uri;
    const xmlChar *localName;
    const xmlChar *prefix;

    if (func->kind == XP3_FUNC_ITEM_COERCED)
        original = func->u.coerced.original;
    if (original->kind == XP3_FUNC_ITEM_MAP)
        snprintf(buf, size, "a map");
    else if (original->kind == XP3_FUNC_ITEM_ARRAY)
        snprintf(buf, size, "an array");
    else if (!xp3FuncItemName(func, &uri, &localName, &prefix))
        snprintf(buf, size, "anonymous function#%d", func->arity);
    else if (prefix != NULL)
        snprintf(buf, size, "%s:%s#%d", (const char *) prefix,
                 (const char *) localName, func->arity);
    else
        snprintf(buf, size, "%s#%d", (const char *) localName,
                 func->arity);
    return(buf);
}

/* The name of the function called, for messages */
static const char *
callName(const xp3FuncCall *call, char *buf, size_t size) {
    char name[XP3_NAME_BUF];

    if (call->func != NULL)
        return(funcItemName(call->func, buf, size));
    snprintf(buf, size, "%s#%d", displayName(call->node, name, sizeof(name)),
             (int) xp3AstChildCount(call->node));
    return(buf);
}

/* Record an XPTY0004 for argument index (1-based) of a call, or for
 * its result if index is 0 */
static void
argumentError(const xp3FuncCall *call, int index, const xp3AstNode *arg,
              const char *problem, const xp3FuncType *type) {
    char name[XP3_NAME_BUF];
    char what[32];
    const char *prefix;

    if (index > 0)
        snprintf(what, sizeof(what), "argument %d", index);
    else
        snprintf(what, sizeof(what), "the result");
    if (type->kind == XP3_AST_ATOMIC_TYPE)
        prefix = "xs:";
    else
        prefix = "";
    evalError(call->ev, XP3_ERR_XPTY0004, arg, "%s of %s %s, where "
              "%s%s%s is expected", what, callName(call, name, sizeof(name)),
              problem, prefix, paramTypeName(type),
              occurrenceIndicator(type));
}

/*
 * Convert an atomic value of an argument to the expected atomic type
 * (XPath 3.1, 3.1.5.2): an untyped value is cast to it, to xs:double
 * for xs:numeric, a number is promoted along xs:decimal, xs:float,
 * xs:double, and xs:anyURI to xs:string (B.1). Takes over the
 * reference to atomic. Returns the value, or NULL on error.
 */
static xp3Atomic *
convertAtomic(const xp3FuncCall *call, xp3Atomic *atomic,
              const xp3FuncType *type, int index, const xp3AstNode *arg) {
    xp3Eval *ev = call->ev;
    xp3Representation rep = xp3TypeRepresentation(atomic->type);
    int target = -1;
    xp3Atomic *result;
    char problem[XP3_NAME_BUF];

    if (atomicMatches(atomic, type->type))
        return(atomic);
    if (atomic->type == XP3_TYPE_UNTYPED_ATOMIC) {
        if (type->type == XP3_SCHEMA_NUMERIC)
            return(castUntyped(ev, atomic, XP3_TYPE_DOUBLE, arg));
        if (xp3TypeDerivesFrom((xp3TypeId) type->type, XP3_TYPE_QNAME) ||
            xp3TypeDerivesFrom((xp3TypeId) type->type, XP3_TYPE_NOTATION)) {
            /* XPTY0117 is new in 3.0; XPath 2.0 had no cast from an
             * untyped value to these types (F&O 1.0, 17.1.1) */
            xp3ErrCode code = XP3_ERR_XPTY0117;

            if (ev->level == XP3_XPATH_20)
                code = XP3_ERR_XPTY0004;
            evalError(ev, code, arg, "an untyped value can't be converted "
                      "to the namespace-sensitive xs:%s",
                      typeName((xp3TypeId) type->type));
            xp3AtomicUnref(atomic);
            return(NULL);
        }
        return(castUntyped(ev, atomic, (xp3TypeId) type->type, arg));
    }
    if ((type->type == XP3_TYPE_DOUBLE) &&
        ((rep == XP3_REP_DECIMAL) || (rep == XP3_REP_FLOAT)))
        target = XP3_TYPE_DOUBLE;
    else if ((type->type == XP3_TYPE_FLOAT) && (rep == XP3_REP_DECIMAL))
        target = XP3_TYPE_FLOAT;
    else if ((type->type == XP3_TYPE_STRING) &&
             (atomic->type == XP3_TYPE_ANY_URI))
        target = XP3_TYPE_STRING;
    if (target < 0) {
        snprintf(problem, sizeof(problem), "is an xs:%s",
                 typeName(atomic->type));
        argumentError(call, index, arg, problem, type);
        xp3AtomicUnref(atomic);
        return(NULL);
    }
    if (xp3CastAtomic(atomic, (xp3TypeId) target, &result) != XP3_ERR_OK) {
        evalNoMemory(ev);
        result = NULL;
    }
    xp3AtomicUnref(atomic);
    return(result);
}

/*
 * Apply the function conversion rules (XPath 3.1, 3.1.5.2) to argument
 * index (1-based) of a call, or to the result of an extension function
 * if index is 0: atomize it if an atomic type is expected, convert
 * each value to that type, and check the result against the type and
 * its occurrence [err:XPTY0004]. XPath 1.0 compatibility mode doesn't
 * exist (doc/DESIGN.md 5.1), so the rules are the same at every level.
 * Takes over the reference to value. Returns the converted value, or
 * NULL on error.
 */
static xp3Value *
convertArgument(const xp3FuncCall *call, xp3Value *value,
                const xp3FuncType *type, int index, const xp3AstNode *arg) {
    xp3Eval *ev = call->ev;
    uint64_t count;
    xp3SeqBuilder builder;
    xp3Iter iter;
    xp3Item item;
    int convert = 0;
    int found;
    const char *problem;

    if (type->kind == XP3_AST_EMPTY_SEQUENCE_TYPE) {
        if (xp3ValueCount(value) == 0)
            return(value);
        argumentError(call, index, arg, "is not the empty sequence", type);
        xp3ValueUnref(value);
        return(NULL);
    }
    if (type->kind == XP3_AST_ATOMIC_TYPE) {
        value = atomize(ev, value, arg);
        if (value == NULL)
            return(NULL);
    }
    count = xp3ValueCount(value);
    problem = occurrenceProblem(count, type->occurrence);
    if (problem != NULL) {
        argumentError(call, index, arg, problem, type);
        xp3ValueUnref(value);
        return(NULL);
    }
    if ((type->kind == XP3_AST_ANY_ITEM_TYPE) || (count == 0))
        return(value);

    /* Most arguments have the expected type already. A range holds
     * integers only: its first item stands for all. */
    xp3IterInit(&iter, value);
    while ((found = xp3IterNext(&iter, &item)) > 0) {
        int matches = paramItemMatches(item, type);

        xp3ItemUnref(item);
        if (!matches) {
            convert = 1;
            break;
        }
        if (value->shape == XP3_SEQ_RANGE)
            break;
        if (evalCount(ev, arg) < 0) {
            xp3ValueUnref(value);
            return(NULL);
        }
    }
    if (found < 0) {
        evalNoMemory(ev);
        xp3ValueUnref(value);
        return(NULL);
    }
    if (!convert)
        return(value);
    if (type->kind != XP3_AST_ATOMIC_TYPE) {
        argumentError(call, index, arg, itemProblem(item), type);
        xp3ValueUnref(value);
        return(NULL);
    }

    builderInit(ev, &builder);
    xp3IterInit(&iter, value);
    while ((found = xp3IterNext(&iter, &item)) > 0) {
        xp3Atomic *atomic;
        xp3ErrCode err;

        if (evalCount(ev, arg) < 0) {
            xp3ItemUnref(item);
            goto error;
        }
        /* Atomized: atomic values only */
        atomic = convertAtomic(call, item.u.atomic, type, index, arg);
        if (atomic == NULL)
            goto error;
        err = xp3SeqBuilderAdd(&builder, xp3ItemFromAtomic(atomic));
        if (err != XP3_ERR_OK) {
            evalBuildError(ev, err, arg);
            goto error;
        }
    }
    if (found < 0) {
        evalNoMemory(ev);
        goto error;
    }
    xp3ValueUnref(value);
    return(builderFinish(ev, &builder));

error:
    xp3SeqBuilderClear(&builder);
    xp3ValueUnref(value);
    return(NULL);
}

/* Whether a call has an argument placeholder, as in f(?, 1) */
static int
hasPlaceholder(const xp3AstNode *node) {
    const xp3AstNode *child;

    for (child = node->first; child != NULL; child = child->next) {
        if (child->kind == XP3_AST_ARG_PLACEHOLDER)
            return(1);
    }
    return(0);
}

/*
 * The size of a sequence an extension function returned, the sum of
 * its items' xp3AtomicSize(), counted up to more than max
 */
static size_t
resultSize(const xp3Value *value, size_t max) {
    size_t size = 0;
    xp3Iter iter;
    xp3Item item;

    xp3IterInit(&iter, value);
    while ((size <= max) && (xp3IterNext(&iter, &item) > 0)) {
        if (item.kind == XP3_ITEM_ATOMIC)
            size += xp3AtomicSize(item.u.atomic, max - size + 1);
        xp3ItemUnref(item);
    }
    return(size);
}

/*
 * Call an extension function with the converted arguments, and convert
 * its result to the declared type with the same rules, as XQuery 3.1,
 * 4.18 does for the result of a function declaration. The result
 * counts against the limits like a sequence the evaluator built.
 */
static xp3Value *
callExtension(const xp3FuncCall *base, const xp3ExtFunction *func,
              xp3Value **args, int count) {
    xp3Eval *ev = base->ev;
    const xp3AstNode *node = base->node;
    xp3FunctionCall call;
    xp3Value *result;
    int tooManyItems;
    int tooManyBytes;

    call.base = *base;
    result = func->impl(&call, args, count, func->userData);
    /* An implementation that raised an error and returned a value
     * anyway still fails */
    if (ev->err != NULL) {
        xp3ValueUnref(result);
        return(NULL);
    }
    if (result == NULL) {
        evalNoMemory(ev);
        return(NULL);
    }
    /* Ranges never count, as everywhere else. While folding, the
     * size of a single value is checked by evalExpr(). */
    tooManyItems = (result->shape != XP3_SEQ_RANGE) &&
                   (xp3ValueCount(result) > ev->maxItems);
    tooManyBytes = (ev->maxBytes > 0) && (result->shape == XP3_SEQ_ARRAY) &&
                   (resultSize(result, ev->maxBytes) > ev->maxBytes);
    if (tooManyItems || tooManyBytes) {
        evalBuildError(ev, XP3_ERR_LIMIT, node);
        xp3ValueUnref(result);
        return(NULL);
    }
    return(convertArgument(base, result, &func->info.result, 0, node));
}

/*
 * Function items
 *
 * Making them: named function references (XPath 3.1, 3.1.6), inline
 * function expressions (3.1.7) and partial function application
 * (3.1.5.1). Calling them: dynamic function calls (3.2.2) and arrows to
 * a function expression (3.16), evaluated as 3.1.5.1 says, with
 * function coercion (3.1.5.3) where a value must match a typed
 * function test. See doc/DESIGN.md 7.1.
 */

/* The parts of an evaluation that come from its expression and its
 * clock, saved while a function item of another expression or another
 * evaluation runs */
typedef struct {
    const xp3Expr *expr;
    xp3Value **slots;
    int slotCount;
    xp3LanguageLevel level;
    const xp3StaticNamespaces *namespaces;
    const xmlChar *baseUri;
    const xp3DecimalFormats *decimalFormats;
    xp3Clock clock;
} xp3SavedContext;

static xp3Value *
callItem(xp3Eval *ev, xp3FuncItem *func, xp3Value **args,
         const xp3AstNode *node);
static xp3Value *
dispatchItem(xp3Eval *ev, xp3FuncItem *func, xp3Value **args,
             const xp3AstNode *node);

/* Release the arguments in an array, setting them to NULL; NULL ones,
 * placeholders, are skipped */
static void
releaseArgs(xp3Value **args, int count) {
    int i;

    for (i = 0; i < count; i++) {
        xp3ValueUnref(args[i]);
        args[i] = NULL;
    }
}

/* An array for count values: fixed, of XP3_CALL_ARGS, if they fit,
 * else a new one. Returns NULL after recording an error. */
static xp3Value **
valueArray(xp3Eval *ev, int count, xp3Value **fixed) {
    xp3Value **values;

    if (count <= XP3_CALL_ARGS)
        return(fixed);
    if ((size_t) count > SIZE_MAX / sizeof(xp3Value *)) {
        evalNoMemory(ev);
        return(NULL);
    }
    values = xmlMalloc((size_t) count * sizeof(xp3Value *));
    if (values == NULL)
        evalNoMemory(ev);
    return(values);
}

/* Count a level of nesting for a call of a function item, which
 * evalNode() doesn't see (callItem()). Returns 0, or -1 after
 * recording LIMIT. */
static int
enterCall(xp3Eval *ev, const xp3AstNode *node) {
    if (ev->depth >= ev->maxDepth) {
        evalError(ev, XP3_ERR_LIMIT, node, "the evaluation needs more "
                  "than %u levels of nesting", ev->maxDepth);
        return(-1);
    }
    ev->depth++;
    return(0);
}

/*
 * Making function items
 */

/* A new function item of a kind, which holds a reference to owner, the
 * expression whose tree it refers to. Returns NULL after recording an
 * error. Folding has no expression and makes none. */
static xp3FuncItem *
newFuncItem(xp3Eval *ev, xp3FuncItemKind kind, const xp3Expr *owner,
            int arity) {
    xp3FuncItem *func;

    if (owner == NULL) {
        evalError(ev, XP3_ERR_NEEDS_CONTEXT, NULL, "function items are "
                  "not made while folding");
        return(NULL);
    }
    func = xp3FuncItemNew(kind, owner, arity);
    if (func == NULL)
        evalNoMemory(ev);
    return(func);
}

/* The function item of a function item, a map or an array, with a
 * reference: a map or an array is wrapped in a function item of its
 * own (xp3FuncItemFromMap(), xp3FuncItemFromArray()). Returns NULL
 * after recording an error. */
static xp3FuncItem *
itemFunction(xp3Eval *ev, xp3Item item) {
    xp3FuncItem *func;

    if (item.kind == XP3_ITEM_FUNCTION)
        return(xp3FuncItemRef(item.u.function));
    if (item.kind == XP3_ITEM_ARRAY)
        func = xp3FuncItemFromArray(item.u.array);
    else
        func = xp3FuncItemFromMap(item.u.map);
    if (func == NULL)
        evalNoMemory(ev);
    return(func);
}

/*
 * Fix the current dateTime and implicit timezone of the evaluation,
 * reading the clock now if it wasn't read yet, so that a function item
 * made now and called later, also by another evaluation, gives the
 * values this evaluation gives (D72).
 */
static void
fixClock(xp3Eval *ev) {
    xp3DateTime now;

    /* An error only means that a dateTime the dynamic context set
     * can't be moved to its timezone; the clock is read anyway */
    (void) xp3ClockNow(&ev->clock, &now);
}

/*
 * A named function item: a built-in or extension function with its
 * info, or a constructor function without, whose target type is type.
 * A focus-dependent or context-dependent function (F&O 3.1, 1.7.4)
 * captures the focus and the clock where it is made (XPath 3.1,
 * 3.1.6). The name is in the tree, or in qname, which the item then
 * holds. Returns NULL after recording an error.
 */
static xp3FuncItem *
newNamedItem(xp3Eval *ev, const xp3FuncInfo *info, int arity, int type,
             const xmlChar *uri, const xmlChar *localName,
             const xmlChar *prefix, xp3Atomic *qname) {
    xp3FuncItem *func = newFuncItem(ev, XP3_FUNC_ITEM_NAMED, ev->expr,
                                    arity);

    if (func == NULL)
        return(NULL);
    func->u.named.info = info;
    func->u.named.type = type;
    func->u.named.uri = uri;
    func->u.named.localName = localName;
    func->u.named.prefix = xp3FuncNamePrefix(uri, prefix);
    if (qname != NULL)
        func->u.named.qname = xp3AtomicRef(qname);
    if ((info != NULL) &&
        (info->flags & (XP3_FUNC_FOCUS | XP3_FUNC_CONTEXT))) {
        func->u.named.captured = 1;
        if (ev->focus.present) {
            func->u.named.focus.item = xp3ItemRef(ev->focus.item);
            func->u.named.focus.present = 1;
            func->u.named.focus.position = ev->focus.position;
            func->u.named.focus.size = ev->focus.size;
        }
        fixClock(ev);
        func->clock = ev->clock;
    }
    return(func);
}

/* The named function item of a reference, or of a call with
 * placeholders, to the function a node resolved to */
static xp3FuncItem *
nodeFunction(xp3Eval *ev, const xp3AstNode *node, int arity) {
    int type = 0;

    if (node->flags & XP3_AST_CONSTRUCTOR)
        type = node->op;
    return(newNamedItem(ev, node->func, arity, type, node->uri, node->text,
                        node->prefix, NULL));
}

/* name#arity (XPath 3.1, 3.1.6) */
static XP3_NOINLINE xp3Value *
evalFunctionRef(xp3Eval *ev, const xp3AstNode *node) {
    int arity = 1;
    xp3FuncItem *func;

    /* A constructor function has its type in place of the arity */
    if (!(node->flags & XP3_AST_CONSTRUCTOR))
        arity = node->op;
    func = nodeFunction(ev, node, arity);
    if (func == NULL)
        return(NULL);
    return(evalSingle(ev, xp3ItemFromFunction(func)));
}

/*
 * function($x) { ... } (XPath 3.1, 3.1.7): the item captures the
 * values of the variables the body uses from outside, which static
 * analysis listed, and the clock.
 */
static XP3_NOINLINE xp3Value *
evalInlineFunction(xp3Eval *ev, const xp3AstNode *node) {
    const xp3AstNode *child;
    xp3FuncItem *func;
    int arity = 0;
    int i;

    for (child = node->first; child->kind == XP3_AST_PARAM;
         child = child->next)
        arity++;
    func = newFuncItem(ev, XP3_FUNC_ITEM_INLINE, ev->expr, arity);
    if (func == NULL)
        return(NULL);
    func->u.inl.node = node;
    if (node->op > 0) {
        xp3Value **values;

        /* Each captured value counts a step */
        if (evalSteps(ev, node, (uint64_t) node->op) < 0) {
            xp3FuncItemUnref(func);
            return(NULL);
        }
        values = xmlMalloc((size_t) node->op * sizeof(xp3Value *));
        if (values == NULL) {
            xp3FuncItemUnref(func);
            evalNoMemory(ev);
            return(NULL);
        }
        /* The values hold constants of this expression only, which
         * the item keeps alive (see callInContext()) */
        for (i = 0; i < node->op; i++)
            values[i] = xp3ValueRef(ev->slots[node->captures[i]]);
        func->u.inl.values = values;
    }
    fixClock(ev);
    func->clock = ev->clock;
    return(evalSingle(ev, xp3ItemFromFunction(func)));
}

/*
 * Conversion to the types of a function item's signature
 */

static xp3FuncItem *
coerceFunction(const xp3FuncCall *call, xp3FuncItem *target,
               const xp3SigType *type, int index, const xp3AstNode *arg);

/*
 * Check each item of a value against an item type of the tree, which
 * convertArgument() can't express: a kind test with a name, or a typed
 * function test, to which function items are coerced (XPath 3.1,
 * 3.1.5.3). Takes over the reference to value.
 */
static XP3_NOINLINE xp3Value *
checkItems(const xp3FuncCall *call, xp3Value *value, const xp3SigType *type,
           int index, const xp3AstNode *arg) {
    xp3Eval *ev = call->ev;
    int coerce = (type->type.kind == XP3_AST_FUNCTION_TEST) &&
                 (type->node->op != 0);
    const char *problem;
    xp3SeqBuilder builder;
    xp3Iter iter;
    xp3Item item;
    int found;

    problem = occurrenceProblem(xp3ValueCount(value), type->type.occurrence);
    if (problem != NULL) {
        argumentError(call, index, arg, problem, &type->type);
        xp3ValueUnref(value);
        return(NULL);
    }
    builderInit(ev, &builder);
    xp3IterInit(&iter, value);
    while ((found = xp3IterNext(&iter, &item)) > 0) {
        xp3ErrCode err;

        if (evalCount(ev, arg) < 0) {
            xp3ItemUnref(item);
            goto error;
        }
        if (coerce && ((item.kind == XP3_ITEM_FUNCTION) ||
                       (item.kind == XP3_ITEM_MAP) ||
                       (item.kind == XP3_ITEM_ARRAY))) {
            /* A coerced map or array is a function item, no longer a
             * map or an array; it is checked by each call, never here
             * (D91) */
            xp3FuncItem *target = itemFunction(ev, item);
            xp3FuncItem *coerced = NULL;

            xp3ItemUnref(item);
            if (target != NULL) {
                coerced = coerceFunction(call, target, type, index, arg);
                xp3FuncItemUnref(target);
            }
            if (coerced == NULL)
                goto error;
            item = xp3ItemFromFunction(coerced);
        } else {
            int matches = itemMatches(ev, item, type->node, arg);

            if (matches == 0)
                argumentError(call, index, arg, itemProblem(item),
                              &type->type);
            if (matches <= 0) {
                xp3ItemUnref(item);
                goto error;
            }
        }
        err = xp3SeqBuilderAdd(&builder, item);
        if (err != XP3_ERR_OK) {
            evalBuildError(ev, err, arg);
            goto error;
        }
    }
    if (found < 0) {
        evalNoMemory(ev);
        goto error;
    }
    xp3ValueUnref(value);
    return(builderFinish(ev, &builder));

error:
    xp3SeqBuilderClear(&builder);
    xp3ValueUnref(value);
    return(NULL);
}

/*
 * Apply the function conversion rules (XPath 3.1, 3.1.5.2) for a type
 * of a function item's signature, argument index (1-based) or the
 * result if index is 0: those of convertArgument() for the types it
 * handles, else checkItems(). Takes over the reference to value.
 */
static xp3Value *
convertToType(const xp3FuncCall *call, xp3Value *value,
              const xp3SigType *type, int index, const xp3AstNode *arg) {
    if ((type->node == NULL) || (type->type.kind == XP3_AST_ATOMIC_TYPE) ||
        (type->type.kind == XP3_AST_ANY_ITEM_TYPE))
        return(convertArgument(call, value, &type->type, index, arg));
    return(checkItems(call, value, type, index, arg));
}

/*
 * Coerce a function item to a typed function test (XPath 3.1, 3.1.5.3):
 * a function of the same arity that converts its arguments and its
 * result to the types of the test at each call. Another arity is a
 * type error at once. Returns the new item, or NULL after recording an
 * error.
 */
static XP3_NOINLINE xp3FuncItem *
coerceFunction(const xp3FuncCall *call, xp3FuncItem *target,
               const xp3SigType *type, int index, const xp3AstNode *arg) {
    const xp3AstNode *test = type->node;
    int arity = (int) xp3AstChildCount(test) - 1;
    xp3FuncItem *func;
    char problem[64];

    if (target->arity != arity) {
        snprintf(problem, sizeof(problem), "has a function item of arity "
                 "%d", target->arity);
        argumentError(call, index, arg, problem, &type->type);
        return(NULL);
    }
    /* The test belongs to the tree of type->expr */
    func = newFuncItem(call->ev, XP3_FUNC_ITEM_COERCED, type->expr, arity);
    if (func == NULL)
        return(NULL);
    func->u.coerced.target = xp3FuncItemRef(target);
    func->u.coerced.test = test;
    /* Coerced items nest, so the name is read from here */
    if (target->kind == XP3_FUNC_ITEM_COERCED)
        func->u.coerced.original = target->u.coerced.original;
    else
        func->u.coerced.original = target;
    return(func);
}

/*
 * Copy the constants in a value that passes from the evaluation of one
 * expression to that of another: an argument or the result of a call
 * of another expression's function item, or a fixed argument of a
 * partial application of one. Within an evaluation, values hold
 * constants of the evaluated expression only, so the function items
 * it makes, which keep that expression, need no copies (doc/DESIGN.md
 * 4.1). Counts a step per item looked at and per XP3_BYTES_PER_STEP
 * bytes copied. Takes over the reference; returns NULL after recording
 * an error.
 */
static XP3_NOINLINE xp3Value *
evalDetach(xp3Eval *ev, const xp3AstNode *node, xp3Value *value) {
    size_t bytes;
    size_t items = xp3ValueDetachWork(value, &bytes);

    if (evalSteps(ev, node,
                  (uint64_t) items + bytes / XP3_BYTES_PER_STEP) < 0) {
        xp3ValueUnref(value);
        return(NULL);
    }
    value = xp3ValueDetach(value);
    if (value == NULL)
        evalNoMemory(ev);
    return(value);
}

/*
 * Partial function application (XPath 3.1, 3.1.5.1): a function item
 * that calls target with the arguments that are not NULL, converted
 * now to target's parameter types, and its own arguments in place of
 * the NULLs, the placeholders. Takes over the reference to target and
 * those in args, of which target has target->arity.
 */
static XP3_NOINLINE xp3Value *
partialApply(xp3Eval *ev, xp3FuncItem *target, xp3Value **args,
             const xp3AstNode *node) {
    xp3FuncItem *original = target;
    xp3Value **before = NULL;
    xp3Value **fixed;
    xp3FuncItem *func;
    xp3FuncCall call;
    xp3SigType type;
    int arity = 0;
    int next = 0;
    int i;

    call.ev = ev;
    call.node = node;
    call.func = target;
    for (i = 0; i < target->arity; i++) {
        if (args[i] == NULL) {
            arity++;
            continue;
        }
        xp3FuncItemParamType(target, i, &type);
        args[i] = convertToType(&call, args[i], &type, i + 1, node);
        if (args[i] == NULL)
            goto error;
    }
    /*
     * A partial application of a partial application applies the
     * original function: its fixed arguments, with these in place of
     * its placeholders. So partial applications never nest, and a
     * chain of them neither has to be followed nor gets longer. Its
     * fixed arguments hold constants of its expression, which are
     * copied unless the new item keeps that expression too, as its
     * own or as that of the original.
     */
    if (target->kind == XP3_FUNC_ITEM_PARTIAL) {
        original = target->u.partial.target;
        before = target->u.partial.args;
    }
    if (evalSteps(ev, node, (uint64_t) original->arity) < 0)
        goto error;
    /* original has at least one argument, a placeholder */
    fixed = xmlMalloc((size_t) original->arity * sizeof(xp3Value *));
    if (fixed == NULL) {
        evalNoMemory(ev);
        goto error;
    }
    for (i = 0; i < original->arity; i++) {
        if ((before == NULL) || (before[i] == NULL)) {
            fixed[i] = args[next];
            args[next++] = NULL;
            continue;
        }
        fixed[i] = xp3ValueRef(before[i]);
        if ((target->expr == ev->expr) || (target->expr == original->expr))
            continue;
        fixed[i] = evalDetach(ev, node, fixed[i]);
        if (fixed[i] == NULL) {
            releaseArgs(fixed, i);
            xmlFree(fixed);
            goto error;
        }
    }
    func = newFuncItem(ev, XP3_FUNC_ITEM_PARTIAL, ev->expr, arity);
    if (func == NULL) {
        releaseArgs(fixed, original->arity);
        xmlFree(fixed);
        goto error;
    }
    func->u.partial.target = xp3FuncItemRef(original);
    func->u.partial.args = fixed;
    xp3FuncItemUnref(target);
    return(evalSingle(ev, xp3ItemFromFunction(func)));

error:
    releaseArgs(args, target->arity);
    xp3FuncItemUnref(target);
    return(NULL);
}

/*
 * Calling function items
 */

/* Whether a function item carries a clock: an inline function, or a
 * named one that captured its context */
static int
hasOwnClock(const xp3FuncItem *func) {
    return((func->kind == XP3_FUNC_ITEM_INLINE) ||
           ((func->kind == XP3_FUNC_ITEM_NAMED) && func->u.named.captured));
}

/* Whether two clocks give the same current dateTime and implicit
 * timezone */
static int
sameClock(const xp3Clock *a, const xp3Clock *b) {
    const xp3DateTime *x = &a->now;
    const xp3DateTime *y = &b->now;

    if ((a->hasNow != b->hasNow) || (a->hasTimezone != b->hasTimezone) ||
        (a->hasTimezone && (a->timezone != b->timezone)))
        return(0);
    if (!a->hasNow)
        return(1);
    return((x->year == y->year) && (x->month == y->month) &&
           (x->day == y->day) && (x->hour == y->hour) &&
           (x->minute == y->minute) && (x->second == y->second) &&
           (x->nanosecond == y->nanosecond) &&
           (x->timezone == y->timezone));
}

/* Whether a function item must run with its own expression or clock,
 * see callInContext() */
static int
needsOwnContext(const xp3Eval *ev, const xp3FuncItem *func) {
    if (func->expr != ev->expr)
        return(1);
    return(hasOwnClock(func) && !sameClock(&ev->clock, &func->clock));
}

/*
 * Call a function item of another expression, or made by another
 * evaluation: for the call, its expression's level, static context
 * and slots, and its clock, replace those of the evaluation (D64,
 * D72). The slots are new: a function only reads those it binds. The
 * limits, the trace function and the document resolver stay those of
 * the evaluation. The arguments and the result of a function of
 * another expression are copied out of the constants of the
 * expression they come from (evalDetach()).
 */
static XP3_NOINLINE xp3Value *
callInContext(xp3Eval *ev, xp3FuncItem *func, xp3Value **args,
              const xp3AstNode *node) {
    const xp3Expr *expr = func->expr;
    int otherExpr = (expr != ev->expr);
    xp3SavedContext saved;
    xp3Value **slots = NULL;
    xp3Value *result;
    int i;

    for (i = 0; otherExpr && (i < func->arity); i++) {
        if (args[i] == NULL)
            continue;
        args[i] = evalDetach(ev, node, args[i]);
        if (args[i] == NULL) {
            releaseArgs(args, func->arity);
            return(NULL);
        }
    }
    if (otherExpr && (expr->slotCount > 0)) {
        slots = xmlMalloc((size_t) expr->slotCount * sizeof(xp3Value *));
        if (slots == NULL) {
            releaseArgs(args, func->arity);
            evalNoMemory(ev);
            return(NULL);
        }
        memset(slots, 0, (size_t) expr->slotCount * sizeof(xp3Value *));
    }
    saved.expr = ev->expr;
    saved.slots = ev->slots;
    saved.slotCount = ev->slotCount;
    saved.level = ev->level;
    saved.namespaces = ev->namespaces;
    saved.baseUri = ev->baseUri;
    saved.decimalFormats = ev->decimalFormats;
    saved.clock = ev->clock;
    if (otherExpr) {
        ev->expr = expr;
        ev->slots = slots;
        ev->slotCount = expr->slotCount;
        ev->level = expr->level;
        ev->namespaces = expr->namespaces;
        ev->baseUri = expr->baseUri;
        ev->decimalFormats = expr->decimalFormats;
    }
    if (hasOwnClock(func))
        ev->clock = func->clock;

    /* callItem() counted the level of this call */
    result = dispatchItem(ev, func, args, node);

    if (otherExpr) {
        /* The function gave back the slots it bound: all are NULL */
        for (i = 0; i < ev->slotCount; i++)
            xp3ValueUnref(ev->slots[i]);
        xmlFree(ev->slots);
    }
    ev->expr = saved.expr;
    ev->slots = saved.slots;
    ev->slotCount = saved.slotCount;
    ev->level = saved.level;
    ev->namespaces = saved.namespaces;
    ev->baseUri = saved.baseUri;
    ev->decimalFormats = saved.decimalFormats;
    ev->clock = saved.clock;
    if (otherExpr && (result != NULL))
        result = evalDetach(ev, node, result);
    return(result);
}

/*
 * Call a constructor function item: its argument is converted to
 * xs:anyAtomicType? and cast to the target type, as T($arg) is
 * ($arg cast as T?) (XPath 3.1, 3.14.4). The cast is that of a
 * CAST_AS node made here, on the stack, for castValue(). Takes over
 * the reference to arg.
 */
static XP3_NOINLINE xp3Value *
callConstructor(const xp3FuncCall *call, xp3Value *arg) {
    static const xp3FuncType anyAtomic = {
        XP3_AST_ATOMIC_TYPE, XP3_TYPE_ANY_ATOMIC, XP3_OCC_OPTIONAL
    };
    const xp3FuncItem *func = call->func;
    xp3AstNode cast;
    xp3AstNode operand;
    xp3AstNode seqType;
    xp3AstNode target;

    arg = convertArgument(call, arg, &anyAtomic, 1, call->node);
    if (arg == NULL)
        return(NULL);
    memset(&cast, 0, sizeof(cast));
    memset(&operand, 0, sizeof(operand));
    memset(&seqType, 0, sizeof(seqType));
    memset(&target, 0, sizeof(target));
    if (call->node != NULL) {
        cast.line = call->node->line;
        cast.column = call->node->column;
    }
    target.kind = XP3_AST_ATOMIC_TYPE;
    target.op = func->u.named.type;
    target.uri = func->u.named.uri;
    target.prefix = func->u.named.prefix;
    target.text = func->u.named.localName;
    seqType.kind = XP3_AST_SEQUENCE_TYPE;
    seqType.op = XP3_OCC_OPTIONAL;
    seqType.first = &target;
    seqType.last = &target;
    operand = cast;
    operand.kind = XP3_AST_ARG_PLACEHOLDER;
    operand.next = &seqType;
    cast.kind = XP3_AST_CAST_AS;
    cast.first = &operand;
    cast.last = &seqType;
    return(castValue(call->ev, &cast, arg));
}

/* Record that the function of an item is not implemented yet */
static XP3_NOINLINE void
callUnsupported(const xp3FuncCall *call) {
    char name[XP3_NAME_BUF];

    evalError(call->ev, XP3_ERR_UNSUPPORTED, call->node, "the function %s "
              "is not implemented yet", callName(call, name, sizeof(name)));
}

/*
 * Call a named function item: the arguments are converted to the
 * parameter types and the function is called as a static call calls
 * it, with the focus it captured if it is context-dependent (D72).
 */
static XP3_NOINLINE xp3Value *
callNamed(xp3Eval *ev, xp3FuncItem *func, xp3Value **args,
          const xp3AstNode *node) {
    const xp3FuncInfo *info = func->u.named.info;
    xp3FuncImpl impl = NULL;
    xp3Value *result = NULL;
    xp3FuncCall call;
    xp3Focus saved;
    int i;

    if (needsOwnContext(ev, func))
        return(callInContext(ev, func, args, node));
    call.ev = ev;
    call.node = node;
    call.func = func;
    if (info == NULL)
        return(callConstructor(&call, args[0]));
    if (!(info->flags & XP3_FUNC_EXTENSION)) {
        impl = xp3FuncImplementation(info);
        if (impl == NULL) {
            callUnsupported(&call);
            releaseArgs(args, func->arity);
            return(NULL);
        }
    }
    for (i = 0; i < func->arity; i++) {
        /* A variadic function's further arguments are like its last */
        const xp3FuncType *type = &info->params[(i < info->arity) ?
                                                i : info->arity - 1];

        args[i] = convertArgument(&call, args[i], type, i + 1, node);
        if (args[i] == NULL) {
            releaseArgs(args, func->arity);
            return(NULL);
        }
    }

    saved = ev->focus;
    if (func->u.named.captured) {
        ev->focus.item = func->u.named.focus.item;
        ev->focus.present = func->u.named.focus.present;
        ev->focus.position = func->u.named.focus.position;
        ev->focus.size = func->u.named.focus.size;
    }
    if (info->flags & XP3_FUNC_EXTENSION) {
        /* The info is the first field of its xp3ExtFunction */
        result = callExtension(&call, (const xp3ExtFunction *) info, args,
                               func->arity);
    } else {
        result = impl(&call, args, func->arity);
        if ((result == NULL) && (ev->err == NULL))
            evalNoMemory(ev);
    }
    ev->focus = saved;
    releaseArgs(args, func->arity);
    return(result);
}

/* Convert the arguments of a call of an inline function to its
 * declared parameter types. Returns 0, or -1 after releasing them. */
static XP3_NOINLINE int
convertInlineArgs(xp3Eval *ev, xp3FuncItem *func, xp3Value **args,
                  const xp3AstNode *node) {
    const xp3AstNode *param = func->u.inl.node->first;
    xp3FuncCall call;
    xp3SigType type;
    int i;

    call.ev = ev;
    call.node = node;
    call.func = func;
    for (i = 0; i < func->arity; i++, param = param->next) {
        /* item()* converts nothing */
        if (param->first == NULL)
            continue;
        xp3SigTypeFromTree(param->first, &type);
        type.expr = func->expr;
        args[i] = convertToType(&call, args[i], &type, i + 1, node);
        if (args[i] == NULL) {
            releaseArgs(args, func->arity);
            return(-1);
        }
    }
    return(0);
}

/* Convert the value of a call of a function item to its result type.
 * Takes over the reference to result. */
static XP3_NOINLINE xp3Value *
convertResult(xp3Eval *ev, xp3FuncItem *func, xp3Value *result,
              const xp3AstNode *node) {
    xp3FuncCall call;
    xp3SigType type;

    call.ev = ev;
    call.node = node;
    call.func = func;
    xp3FuncItemResultType(func, &type);
    return(convertToType(&call, result, &type, 0, node));
}

/*
 * Call an inline function (XPath 3.1, 3.1.5.1): the arguments are
 * converted to the declared parameter types, the captured values and
 * the parameters bound to their slots, and the body evaluated with the
 * focus absent; its value is converted to the declared result type.
 * The slots are given back afterwards, as evalLet() does, so that a
 * function can call itself. They are all different: captured
 * variables are bound outside the function, parameters inside. A
 * recursive function stacks this frame at each level, so the
 * conversions have frames of their own.
 */
static XP3_NOINLINE xp3Value *
callInline(xp3Eval *ev, xp3FuncItem *func, xp3Value **args,
           const xp3AstNode *node) {
    const xp3AstNode *body = func->u.inl.node;
    int captures = body->op;
    xp3Value *fixed[XP3_CALL_ARGS];
    xp3Value **saved;
    const xp3AstNode *param;
    xp3Value *result;
    int present;
    int i;

    if (needsOwnContext(ev, func))
        return(callInContext(ev, func, args, node));
    /* Binding each captured value counts a step */
    if ((captures > 0) && (evalSteps(ev, node, (uint64_t) captures) < 0)) {
        releaseArgs(args, func->arity);
        return(NULL);
    }
    if (convertInlineArgs(ev, func, args, node) < 0)
        return(NULL);
    saved = valueArray(ev, captures + func->arity, fixed);
    if (saved == NULL) {
        releaseArgs(args, func->arity);
        return(NULL);
    }

    for (i = 0; i < captures; i++) {
        int slot = body->captures[i];

        saved[i] = ev->slots[slot];
        ev->slots[slot] = xp3ValueRef(func->u.inl.values[i]);
    }
    for (i = 0, param = body->first; i < func->arity;
         i++, param = param->next) {
        saved[captures + i] = ev->slots[param->op];
        ev->slots[param->op] = args[i];
        args[i] = NULL;
    }
    present = ev->focus.present;
    ev->focus.present = 0;
    result = evalExpr(ev, body->last);
    ev->focus.present = present;
    for (i = 0, param = body->first; i < func->arity;
         i++, param = param->next) {
        xp3ValueUnref(ev->slots[param->op]);
        ev->slots[param->op] = saved[captures + i];
    }
    for (i = 0; i < captures; i++) {
        int slot = body->captures[i];

        xp3ValueUnref(ev->slots[slot]);
        ev->slots[slot] = saved[i];
    }
    if (saved != fixed)
        xmlFree(saved);

    if (result == NULL)
        return(NULL);
    return(convertResult(ev, func, result, node));
}

/* Call a partial application: its fixed arguments and the given ones
 * in place of the placeholders, to its target. The fixed arguments
 * hold constants of its expression, so the call goes through
 * callInContext() from another one. */
static XP3_NOINLINE xp3Value *
callPartial(xp3Eval *ev, xp3FuncItem *func, xp3Value **args,
            const xp3AstNode *node) {
    xp3FuncItem *target = func->u.partial.target;
    xp3Value *fixed[XP3_CALL_ARGS];
    xp3Value **all;
    xp3Value *result;
    int next = 0;
    int i;

    if (needsOwnContext(ev, func))
        return(callInContext(ev, func, args, node));
    all = valueArray(ev, target->arity, fixed);
    if (all == NULL) {
        releaseArgs(args, func->arity);
        return(NULL);
    }
    for (i = 0; i < target->arity; i++) {
        if (func->u.partial.args[i] != NULL)
            all[i] = xp3ValueRef(func->u.partial.args[i]);
        else
            all[i] = args[next++];
    }
    result = callItem(ev, target, all, node);
    if (all != fixed)
        xmlFree(all);
    return(result);
}

/* Call a coerced function: the arguments are converted to the
 * parameter types of its test, and the result of the original to the
 * result type (XPath 3.1, 3.1.5.3) */
static XP3_NOINLINE xp3Value *
callCoerced(xp3Eval *ev, xp3FuncItem *func, xp3Value **args,
            const xp3AstNode *node) {
    const xp3AstNode *param = func->u.coerced.test->first;
    xp3Value *result;
    xp3FuncCall call;
    xp3SigType type;
    int i;

    call.ev = ev;
    call.node = node;
    call.func = func;
    for (i = 0; i < func->arity; i++, param = param->next) {
        xp3SigTypeFromTree(param, &type);
        type.expr = func->expr;
        args[i] = convertToType(&call, args[i], &type, i + 1, node);
        if (args[i] == NULL) {
            releaseArgs(args, func->arity);
            return(NULL);
        }
    }
    result = callItem(ev, func->u.coerced.target, args, node);
    if (result == NULL)
        return(NULL);
    return(convertResult(ev, func, result, node));
}

/*
 * Call a map or an array with its argument, which is converted by the
 * function conversion rules first: atomized, and one atomic value
 * [err:XPTY0004]. A map gives the value of the key, map:get (XPath
 * 3.1, 3.11.1.2), so an untyped key stays untyped, and a key the map
 * doesn't have gives the empty sequence. An array gives the member at
 * the position, array:get (3.11.2.2, evalArrayGet()). A dynamic call
 * gives the item itself, which needs no function item of its own; the
 * function item of a map or an array gives what it wraps. Takes over
 * the reference to arg.
 */
static XP3_NOINLINE xp3Value *
callContainer(xp3Eval *ev, xp3Item item, xp3Value *arg,
              const xp3AstNode *node) {
    const char *what = "a map";
    const char *expected = "xs:anyAtomicType";
    const char *problem = NULL;
    xp3Value *value = NULL;
    xp3Item key;

    if (item.kind == XP3_ITEM_ARRAY) {
        what = "an array";
        expected = "xs:integer";
    }
    arg = atomize(ev, arg, node);
    if (arg == NULL)
        return(NULL);
    if (xp3ValueCount(arg) == 0)
        problem = "the empty sequence";
    else if (xp3ValueCount(arg) > 1)
        problem = "a sequence of more than one item";
    if (problem != NULL) {
        evalError(ev, XP3_ERR_XPTY0004, node, "the argument of %s is %s, "
                  "where %s is expected", what, problem, expected);
        xp3ValueUnref(arg);
        return(NULL);
    }
    if (xp3ValueItemAt(arg, 0, &key) <= 0) {
        xp3ValueUnref(arg);
        evalNoMemory(ev);
        return(NULL);
    }
    if (item.kind == XP3_ITEM_ARRAY)
        value = evalArrayGet(ev, item.u.array, key.u.atomic, node);
    else
        value = evalMapGet(ev, item.u.map, key.u.atomic, node);
    xp3ItemUnref(key);
    xp3ValueUnref(arg);
    return(value);
}

/* Call a function item by its kind, without counting a level, as
 * callItem() does */
static xp3Value *
dispatchItem(xp3Eval *ev, xp3FuncItem *func, xp3Value **args,
             const xp3AstNode *node) {
    xp3Value *arg;

    switch (func->kind) {
        case XP3_FUNC_ITEM_NAMED:
            return(callNamed(ev, func, args, node));
        case XP3_FUNC_ITEM_INLINE:
            return(callInline(ev, func, args, node));
        case XP3_FUNC_ITEM_PARTIAL:
            return(callPartial(ev, func, args, node));
        case XP3_FUNC_ITEM_MAP:
            arg = args[0];
            args[0] = NULL;
            return(callContainer(ev, xp3ItemFromMap(func->u.map), arg,
                                 node));
        case XP3_FUNC_ITEM_ARRAY:
            arg = args[0];
            args[0] = NULL;
            return(callContainer(ev, xp3ItemFromArray(func->u.array), arg,
                                 node));
        default:
            return(callCoerced(ev, func, args, node));
    }
}

/*
 * Call a function item with func->arity arguments, which are not
 * converted yet. Takes over their references; the array stays the
 * caller's. node is the call, for errors, or NULL. The caller keeps
 * the item alive. The call counts a level of the evaluation depth, so
 * a dynamic call takes two, with the evalNode() of the call: a level
 * of recursion through function items takes more stack than a level
 * of the tree, up to 580 bytes with MinGW (doc/DESIGN.md 7.3). A
 * partial application or a coerced function that calls another item
 * adds a level for that hop.
 */
static xp3Value *
callItem(xp3Eval *ev, xp3FuncItem *func, xp3Value **args,
         const xp3AstNode *node) {
    xp3Value *result;

    if (enterCall(ev, node) < 0) {
        releaseArgs(args, func->arity);
        return(NULL);
    }
    result = dispatchItem(ev, func, args, node);
    ev->depth--;
    return(result);
}

/* Call a function item, or apply it partially if an argument is NULL,
 * a placeholder. Takes over the references in args. */
static xp3Value *
applyItem(xp3Eval *ev, xp3FuncItem *func, xp3Value **args,
          const xp3AstNode *node) {
    int i;

    for (i = 0; i < func->arity; i++) {
        if (args[i] == NULL)
            return(partialApply(ev, xp3FuncItemRef(func), args, node));
    }
    return(callItem(ev, func, args, node));
}

/*
 * Evaluate the arguments of a call into args, NULL for a placeholder:
 * left first, if it is not NULL, then first and its siblings. Returns
 * 0, or -1 after releasing those evaluated.
 */
static int
evalArgs(xp3Eval *ev, const xp3AstNode *left, const xp3AstNode *first,
         xp3Value **args) {
    const xp3AstNode *child;
    int count = 0;

    if (left != NULL) {
        args[0] = evalExpr(ev, left);
        if (args[0] == NULL)
            return(-1);
        count = 1;
    }
    for (child = first; child != NULL; child = child->next) {
        args[count] = NULL;
        if (child->kind != XP3_AST_ARG_PLACEHOLDER) {
            args[count] = evalExpr(ev, child);
            if (args[count] == NULL) {
                releaseArgs(args, count);
                return(-1);
            }
        }
        count++;
    }
    return(0);
}

/*
 * The function a dynamic call or an arrow to a function expression
 * calls: value must be a single function item that takes count
 * arguments, placeholders included [err:XPTY0004] (XPath 3.1,
 * 3.1.5.1). A map or an array is a function of one argument (3.11.1.2,
 * 3.11.2.2). Sets *item to it, borrowed from value. Returns 0, or -1
 * after recording the error.
 */
static XP3_NOINLINE int
callTarget(xp3Eval *ev, const xp3Value *value, int count,
           const xp3AstNode *node, xp3Item *item) {
    int arity = 1;
    int found;

    if (xp3ValueCount(value) != 1) {
        evalError(ev, XP3_ERR_XPTY0004, node, "the function to call is %s, "
                  "not a single function item",
                  (xp3ValueCount(value) == 0) ? "the empty sequence" :
                  "a sequence of more than one item");
        return(-1);
    }
    found = xp3ValueItemAt(value, 0, item);
    if (found < 0) {
        evalNoMemory(ev);
        return(-1);
    }
    /* value holds the item */
    xp3ItemUnref(*item);
    if (item->kind == XP3_ITEM_FUNCTION) {
        arity = item->u.function->arity;
    } else if ((item->kind != XP3_ITEM_MAP) &&
               (item->kind != XP3_ITEM_ARRAY)) {
        evalError(ev, XP3_ERR_XPTY0004, node, "the function to call is %s, "
                  "not a function item", (item->kind == XP3_ITEM_NODE) ?
                  "a node" : "an atomic value");
        return(-1);
    }
    if (arity != count) {
        evalError(ev, XP3_ERR_XPTY0004, node, "a function of arity %d is "
                  "called with %d argument%s", arity, count,
                  (count == 1) ? "" : "s");
        return(-1);
    }
    return(0);
}

/*
 * Call a map or an array with its arguments, of which there is one: as
 * it is, or partially applied if the argument is a placeholder, which
 * gives a function item, not a map or an array (3.1.5.1). Takes over
 * the reference in args.
 */
static xp3Value *
applyContainer(xp3Eval *ev, xp3Item item, xp3Value **args,
               const xp3AstNode *node) {
    xp3FuncItem *func;

    if (args[0] != NULL)
        return(callContainer(ev, item, args[0], node));
    func = itemFunction(ev, item);
    if (func == NULL)
        return(NULL);
    return(partialApply(ev, func, args, node));
}

/*
 * Call the function item in target, which a dynamic call (XPath 3.1,
 * 3.2.2) or an arrow evaluated first, with the arguments left and
 * first and its siblings (evalArgs()), count in all. Takes over the
 * reference to target.
 */
static xp3Value *
callTargetWith(xp3Eval *ev, xp3Value *target, const xp3AstNode *left,
               const xp3AstNode *first, int count, const xp3AstNode *node) {
    xp3Value *fixed[XP3_CALL_ARGS];
    xp3Value **args;
    xp3Item item;
    xp3Value *result = NULL;

    if (callTarget(ev, target, count, node, &item) < 0) {
        xp3ValueUnref(target);
        return(NULL);
    }
    args = valueArray(ev, count, fixed);
    if ((args != NULL) && (evalArgs(ev, left, first, args) == 0)) {
        if (item.kind == XP3_ITEM_FUNCTION)
            result = applyItem(ev, item.u.function, args, node);
        else
            result = applyContainer(ev, item, args, node);
    }
    if (args != fixed)
        xmlFree(args);
    xp3ValueUnref(target);
    return(result);
}

/* E => $f(args) and E => (expr)(args): $f(E, args) (XPath 3.1, 3.16).
 * The function is evaluated first, as in a dynamic call. */
static XP3_NOINLINE xp3Value *
evalArrowCall(xp3Eval *ev, const xp3AstNode *node) {
    const xp3AstNode *function = node->first->next;
    xp3Value *target = evalExpr(ev, function);

    if (target == NULL)
        return(NULL);
    return(callTargetWith(ev, target, node->first, function->next,
                          (int) xp3AstChildCount(node) - 1, node));
}

/* A static call with placeholders, f(?, 1), or an arrow to one: the
 * partial application of the named function item (XPath 3.1,
 * 3.1.5.1) */
static XP3_NOINLINE xp3Value *
evalPartialCall(xp3Eval *ev, const xp3AstNode *node) {
    int arity = (int) xp3AstChildCount(node);
    xp3Value *fixed[XP3_CALL_ARGS];
    xp3Value **args;
    xp3FuncItem *target;
    xp3Value *result = NULL;

    args = valueArray(ev, arity, fixed);
    if (args == NULL)
        return(NULL);
    /* The function captures the focus of the call */
    target = nodeFunction(ev, node, arity);
    if (target == NULL)
        goto done;
    if (evalArgs(ev, NULL, node->first, args) < 0) {
        xp3FuncItemUnref(target);
        goto done;
    }
    result = partialApply(ev, target, args, node);

done:
    if (args != fixed)
        xmlFree(args);
    return(result);
}

/*
 * A static function call (XPath 3.1, 3.1.5), or an arrow to a named
 * function (3.16), whose left side is the first argument: the
 * arguments are evaluated in order and converted to the parameter
 * types, then the implementation is called (3.1.5.1).
 */
static XP3_NOINLINE xp3Value *
evalCall(xp3Eval *ev, const xp3AstNode *node) {
    const xp3FuncInfo *info = node->func;
    xp3Value *fixed[XP3_CALL_ARGS];
    xp3Value **args = fixed;
    const xp3AstNode *child;
    xp3Value *result = NULL;
    xp3FuncImpl impl = NULL;
    xp3FuncCall call;
    size_t arity = xp3AstChildCount(node);
    int count = 0;
    int i;

    if (hasPlaceholder(node))
        return(evalPartialCall(ev, node));
    if ((node->kind == XP3_AST_ARROW) && (node->op == XP3_ARROW_EXPR))
        return(evalArrowCall(ev, node));
    if (!(info->flags & XP3_FUNC_EXTENSION)) {
        impl = xp3FuncImplementation(info);
        if (impl == NULL)
            return(evalUnsupported(ev, node));
    }

    if (arity > XP3_CALL_ARGS) {
        if (arity > SIZE_MAX / sizeof(xp3Value *)) {
            evalNoMemory(ev);
            return(NULL);
        }
        args = xmlMalloc(arity * sizeof(xp3Value *));
        if (args == NULL) {
            evalNoMemory(ev);
            return(NULL);
        }
    }
    call.ev = ev;
    call.node = node;
    call.func = NULL;
    for (child = node->first; child != NULL; child = child->next) {
        /* A variadic function's further arguments are like its last */
        const xp3FuncType *type = &info->params[(count < info->arity) ?
                                                count : info->arity - 1];
        xp3Value *value = evalExpr(ev, child);

        if (value != NULL)
            value = convertArgument(&call, value, type, count + 1, child);
        if (value == NULL)
            goto done;
        args[count++] = value;
    }

    if (info->flags & XP3_FUNC_EXTENSION) {
        /* The info is the first field of its xp3ExtFunction */
        result = callExtension(&call, (const xp3ExtFunction *) info, args,
                               count);
        goto done;
    }
    result = impl(&call, args, count);
    if ((result == NULL) && (ev->err == NULL))
        evalNoMemory(ev);

done:
    for (i = 0; i < count; i++)
        xp3ValueUnref(args[i]);
    if (args != fixed)
        xmlFree(args);
    return(result);
}

/*
 * The call interface of xp3func.h
 */

/**
 * Get the focus of a call, for the functions that depend on it.
 *
 * @param call      the call
 * @param item      set to the context item, borrowed; may be NULL
 * @param position  set to the context position; may be NULL
 * @param size      set to the context size; may be NULL
 * @returns 0, or -1 after recording XPDY0002 if the focus is absent
 */
int
xp3FuncFocus(xp3FuncCall *call, xp3Item *item, uint64_t *position,
             uint64_t *size) {
    const xp3Focus *focus = &call->ev->focus;
    char name[XP3_NAME_BUF];

    if (!focus->present) {
        evalError(call->ev, XP3_ERR_XPDY0002, call->node, "%s needs the "
                  "focus, and the context item is absent",
                  callName(call, name, sizeof(name)));
        return(-1);
    }
    if (item != NULL)
        *item = focus->item;
    if (position != NULL)
        *position = focus->position;
    if (size != NULL)
        *size = focus->size;
    return(0);
}

/**
 * Record an error at the position of a call, unless one is recorded
 * already. XP3_ERR_NO_MEMORY needs no message.
 *
 * @param call    the call
 * @param code    the error code
 * @param format  the message, as for printf()
 * @param ...     its arguments
 */
void
xp3FuncError(xp3FuncCall *call, xp3ErrCode code, const char *format, ...) {
    va_list args;

    va_start(args, format);
    evalErrorV(call->ev, code, call->node, format, args);
    va_end(args);
}

/**
 * Record an error with a code of any namespace, as fn:error raises
 * them, at the position of a call.
 *
 * @param call         the call
 * @param uri          the namespace of the code, NULL for none
 * @param localName    the local name of the code, or NULL for
 *                     err:FOER0000
 * @param description  the message, may be NULL
 */
void
xp3FuncUserError(xp3FuncCall *call, const xmlChar *uri,
                 const xmlChar *localName, const xmlChar *description) {
    xp3Eval *ev = call->ev;

    if (ev->err != NULL)
        return;
    ev->err = xp3ErrorNewUser(uri, localName, description);
    if (!ev->err->isStatic && (call->node != NULL)) {
        ev->err->line = call->node->line;
        ev->err->column = call->node->column;
    }
}

/**
 * Count steps of work done by a call, such as items copied, against
 * the limit of the evaluation.
 *
 * @param call   the call
 * @param steps  the number of steps
 * @returns 0, or -1 after recording LIMIT
 */
int
xp3FuncSteps(xp3FuncCall *call, uint64_t steps) {
    return(evalSteps(call->ev, call->node, steps));
}

/**
 * Count the steps of reading or making strings: one per
 * XP3_BYTES_PER_STEP bytes, counted by totals, so that a short string
 * costs nothing.
 *
 * @param call   the call
 * @param bytes  the bytes read or made
 * @returns 0, or -1 after recording LIMIT
 */
int
xp3FuncBytes(xp3FuncCall *call, uint64_t bytes) {
    return(evalSteps(call->ev, call->node, bytes / XP3_BYTES_PER_STEP));
}

/**
 * Check, before building it, that a string of a call's result fits
 * the byte limit of a fold, as sequences are checked item by item
 * (evalCheckSize()). Without folding there is no such limit.
 *
 * @param call  the call
 * @param len   the length of the string in bytes
 * @returns 0, or -1 after recording LIMIT
 */
int
xp3FuncStringFits(xp3FuncCall *call, size_t len) {
    char name[XP3_NAME_BUF];

    if ((call->ev->maxBytes == 0) || (len <= call->ev->maxBytes))
        return(0);
    evalError(call->ev, XP3_ERR_LIMIT, call->node, "the result of %s "
              "would have more than %lu bytes",
              callName(call, name, sizeof(name)),
              (unsigned long) call->ev->maxBytes);
    return(-1);
}

/**
 * Get the language level of the evaluation, for operations that differ
 * between the levels, such as ordering binary values.
 *
 * @param call  the call
 * @returns the language level
 */
xp3LanguageLevel
xp3FuncLevel(xp3FuncCall *call) {
    return(call->ev->level);
}

/**
 * Get the clock of the evaluation, for the implicit timezone. While
 * folding it isn't available, and asking it fails with NEEDS_CONTEXT.
 *
 * @param call  the call
 * @returns the clock
 */
xp3Clock *
xp3FuncClock(xp3FuncCall *call) {
    return(&call->ev->clock);
}

/**
 * Get the static base URI of the evaluation, which the compiled
 * expression keeps. While folding there is none.
 *
 * @param call  the call
 * @returns the URI, or NULL if there is none
 */
const xmlChar *
xp3FuncBaseUri(xp3FuncCall *call) {
    return(call->ev->baseUri);
}

/**
 * Find the namespace URI of a prefix among the statically known
 * namespaces, which the compiled expression keeps for the calls that
 * need them (xp3FuncNeedsNamespaces()).
 *
 * @param call    the call
 * @param prefix  the prefix
 * @returns the URI, or NULL if the prefix is not bound or the
 *          expression kept no namespaces
 */
const xmlChar *
xp3FuncStaticNamespace(xp3FuncCall *call, const xmlChar *prefix) {
    return(xp3StaticNamespaceUri(call->ev->namespaces, prefix));
}

/**
 * Find a decimal format among those the compiled expression keeps for
 * fn:format-number (xp3FuncNeedsDecimalFormats()), also while folding.
 *
 * @param call  the call
 * @param uri   the namespace URI of the name, NULL for none
 * @param name  the local name, or NULL for the unnamed format
 * @returns the format, or NULL if none has a name given
 */
const xp3DecimalFormat *
xp3FuncDecimalFormat(xp3FuncCall *call, const xmlChar *uri,
                     const xmlChar *name) {
    return(xp3DecimalFormatFind(call->ev->decimalFormats, uri, name));
}

/**
 * Pass a value and its label to the trace function of the evaluation,
 * if the dynamic context has one; otherwise do nothing.
 *
 * @param call   the call
 * @param value  the value, borrowed for the call
 * @param label  the label, or NULL
 */
void
xp3FuncTrace(xp3FuncCall *call, const xp3Value *value, const xmlChar *label) {
    xp3Eval *ev = call->ev;

    if (ev->traceFunc == NULL)
        return;
    ev->traceFunc(value, label, ev->traceData);
}

/**
 * Start building a sequence with the limits of the evaluation.
 *
 * @param call     the call
 * @param builder  the builder
 */
void
xp3FuncBuilderInit(xp3FuncCall *call, xp3SeqBuilder *builder) {
    builderInit(call->ev, builder);
}

/**
 * Add an item to a sequence being built. Takes over the item's
 * reference, also on failure.
 *
 * @param call     the call
 * @param builder  the builder, from xp3FuncBuilderInit()
 * @param item     the item
 * @returns 0, or -1 after recording LIMIT or NO_MEMORY; the caller
 *          then clears the builder
 */
int
xp3FuncBuilderAdd(xp3FuncCall *call, xp3SeqBuilder *builder, xp3Item item) {
    xp3ErrCode err = xp3SeqBuilderAdd(builder, item);

    if (err == XP3_ERR_OK)
        return(0);
    evalBuildError(call->ev, err, call->node);
    return(-1);
}

/**
 * Sort the nodes of a sequence being built into document order and
 * remove duplicates, as paths do, with the document order table of
 * the evaluation.
 *
 * @param call     the call
 * @param builder  the builder, from xp3FuncBuilderInit(), with nodes
 *                 only
 * @returns 0, or -1 after recording NO_MEMORY or XPTY0004 for a node
 *          that is not part of the data model; the caller then clears
 *          the builder
 */
int
xp3FuncSortNodes(xp3FuncCall *call, xp3SeqBuilder *builder) {
    xp3ErrCode err = evalSortNodes(call->ev, builder);
    char name[XP3_NAME_BUF];

    if (err == XP3_ERR_OK)
        return(0);
    if (err == XP3_ERR_NO_MEMORY)
        evalNoMemory(call->ev);
    else
        evalError(call->ev, err, call->node, "a node of the argument of %s "
                  "is not part of the data model",
                  callName(call, name, sizeof(name)));
    return(-1);
}

/**
 * Get the position of a node in the document order of the evaluation,
 * from 0, with the table paths sort with: the nodes of a tree in
 * document order, and the trees in the order the table first indexed
 * them.
 *
 * @param call      the call
 * @param node      the node
 * @param position  set to its position
 * @returns 0, or -1 after recording NO_MEMORY or XPTY0004 for a node
 *          that is not part of the data model
 */
int
xp3FuncNodePosition(xp3FuncCall *call, xmlNodePtr node, size_t *position) {
    xp3Eval *ev = call->ev;
    char name[XP3_NAME_BUF];
    xp3ErrCode err;

    if (evalOrder(ev) == NULL)
        return(-1);
    err = xp3DocOrderPosition(ev->order, node, position);
    if (err == XP3_ERR_OK)
        return(0);
    if (err == XP3_ERR_NO_MEMORY)
        evalNoMemory(ev);
    else
        evalError(ev, err, call->node, "the node of %s is not part of the "
                  "data model", callName(call, name, sizeof(name)));
    return(-1);
}

/**
 * Create the holder of a tree that a call builds, and keep it until
 * the evaluation ends, so that no tree built during the evaluation is
 * freed before it ends and none can take over the addresses of
 * another's nodes, on which document order and fn:generate-id rely
 * (doc/DESIGN.md 4.6). The document's URL is the static base URI, for
 * the base URI of its nodes. The call builds the tree and returns its
 * nodes as items, which hold references of their own; on an error,
 * the evaluation frees what it built.
 *
 * @param call  the call
 * @param doc   the document to hold, taken over also on failure, or
 *              NULL for a new empty one
 * @returns the tree, borrowed from the evaluation, or NULL after
 *          recording NO_MEMORY
 */
xp3Tree *
xp3FuncNewTree(xp3FuncCall *call, xmlDocPtr doc) {
    xp3Eval *ev = call->ev;
    xp3Tree *tree;

    if (ev->treeCount == ev->treeCap) {
        size_t cap = 8;
        xp3Tree **trees = NULL;

        if (ev->treeCap > 0)
            cap = ev->treeCap * 2;
        if (cap <= SIZE_MAX / sizeof(*trees))
            trees = xmlRealloc(ev->trees, cap * sizeof(*trees));
        if (trees == NULL) {
            xmlFreeDoc(doc);
            evalNoMemory(ev);
            return(NULL);
        }
        ev->trees = trees;
        ev->treeCap = cap;
    }
    tree = xp3TreeNew(doc);
    if (tree == NULL) {
        evalNoMemory(ev);
        return(NULL);
    }
    if (ev->baseUri != NULL) {
        tree->doc->URL = xmlStrdup(ev->baseUri);
        if (tree->doc->URL == NULL) {
            xp3TreeUnref(tree);
            evalNoMemory(ev);
            return(NULL);
        }
    }
    ev->trees[ev->treeCount++] = tree;
    return(tree);
}

/**
 * Get the cache of compiled regular expressions of the evaluation,
 * created when first needed and freed with the evaluation, so that a
 * pattern used in a loop is compiled once (doc/DESIGN.md 6.4).
 *
 * @param call  the call
 * @returns the cache, or NULL after recording NO_MEMORY
 */
xp3RegexCache *
xp3FuncRegexCache(xp3FuncCall *call) {
    xp3Eval *ev = call->ev;

    if (ev->regexes == NULL) {
        ev->regexes = xp3RegexCacheNew();
        if (ev->regexes == NULL)
            evalNoMemory(ev);
    }
    return(ev->regexes);
}

/**
 * Get the documents of the evaluation, the table that keeps fn:doc
 * stable (xp3fndoc.c), created when first needed and freed with the
 * evaluation, as the cache of regular expressions is. Without a
 * resolver in the dynamic context there is no table, and while
 * folding there is no resolver.
 *
 * @param call   the call
 * @param cache  set to the table, or to NULL if there is no resolver
 * @returns 0, or -1 after recording NO_MEMORY
 */
int
xp3FuncDocCache(xp3FuncCall *call, xp3DocCache **cache) {
    xp3Eval *ev = call->ev;

    *cache = NULL;
    if (ev->docResolver == NULL)
        return(0);
    if (ev->docs == NULL) {
        ev->docs = xp3DocCacheNew(ev->docResolver, ev->docResolverData);
        if (ev->docs == NULL) {
            evalNoMemory(ev);
            return(-1);
        }
    }
    *cache = ev->docs;
    return(0);
}

/**
 * Get the text resources of the evaluation, the table that keeps
 * fn:json-doc stable (xp3fndoc.c), created when first needed and freed
 * with the evaluation, as the table of documents is. Without a text
 * resolver in the dynamic context there is no table, and while folding
 * there is no resolver.
 *
 * @param call   the call
 * @param cache  set to the table, or to NULL if there is no resolver
 * @returns 0, or -1 after recording NO_MEMORY
 */
int
xp3FuncTextCache(xp3FuncCall *call, xp3TextCache **cache) {
    xp3Eval *ev = call->ev;

    *cache = NULL;
    if (ev->textResolver == NULL)
        return(0);
    if (ev->texts == NULL) {
        ev->texts = xp3TextCacheNew(ev->textResolver,
                                    ev->textResolverData);
        if (ev->texts == NULL) {
            evalNoMemory(ev);
            return(-1);
        }
    }
    *cache = ev->texts;
    return(0);
}

/**
 * Get the environment variables of the evaluation: the list of its
 * dynamic context as it was when the evaluation started.
 *
 * @param call  the call
 * @returns the list, or NULL for none
 */
const xp3Environment *
xp3FuncEnvironment(xp3FuncCall *call) {
    return(call->ev->environment);
}

/**
 * Get the seed of fn:random-number-generator without a seed, which the
 * caller draws if it isn't drawn yet; it stays the same for the rest of
 * the evaluation.
 *
 * @param call  the call
 * @returns the seed of the evaluation
 */
xp3RandomSeed *
xp3FuncRandomSeed(xp3FuncCall *call) {
    return(&call->ev->randomSeed);
}

/**
 * Finish a sequence being built.
 *
 * @param call     the call
 * @param builder  the builder, empty afterwards
 * @returns the sequence, or NULL after recording an error
 */
xp3Value *
xp3FuncBuilderFinish(xp3FuncCall *call, xp3SeqBuilder *builder) {
    return(builderFinish(call->ev, builder));
}

/**
 * Start building a map with the limits of the evaluation: as many
 * entries as a sequence may have items, and while folding the bytes of
 * a value (D88).
 *
 * @param call     the call
 * @param builder  the builder
 */
void
xp3FuncMapBuilderInit(xp3FuncCall *call, xp3MapBuilder *builder) {
    mapBuilderInit(call->ev, builder);
}

/**
 * Record the failure of a map builder (xp3MapBuilderPut(),
 * xp3MapBuilderRemove()).
 *
 * @param call  the call
 * @param code  XP3_ERR_LIMIT or XP3_ERR_NO_MEMORY
 */
void
xp3FuncMapError(xp3FuncCall *call, xp3ErrCode code) {
    evalMapError(call->ev, code, call->node);
}

/**
 * Count the steps of a map operation: one, and its work, which starts
 * again from zero (D88).
 *
 * @param call  the call
 * @param work  the work of the operation
 * @returns 0, or -1 after recording LIMIT
 */
int
xp3FuncMapWork(xp3FuncCall *call, xp3MapWork *work) {
    return(evalMapWork(call->ev, call->node, work));
}

/**
 * Start building an array with the limits of the evaluation: as many
 * members as a sequence may have items, and while folding the bytes of
 * a value (D92).
 *
 * @param call     the call
 * @param builder  the builder
 */
void
xp3FuncArrayBuilderInit(xp3FuncCall *call, xp3ArrayBuilder *builder) {
    arrayBuilderInit(call->ev, builder);
}

/**
 * Add a member to an array being built, as xp3ArrayBuilderAdd() does,
 * counting its steps.
 *
 * @param call     the call
 * @param builder  the builder
 * @param member   the member, whose reference is taken over, also on
 *                 failure
 * @returns 0, or -1 after recording LIMIT or NO_MEMORY
 */
int
xp3FuncArrayAdd(xp3FuncCall *call, xp3ArrayBuilder *builder,
                xp3Value *member) {
    return(arrayAdd(call->ev, builder, member, call->node));
}

/**
 * Add a member of another array to an array being built, as
 * xp3ArrayBuilderAddMember() does, counting its step.
 *
 * @param call     the call
 * @param builder  the builder
 * @param array    the array
 * @param index    the 0-based index of the member
 * @returns 0, or -1 after recording LIMIT or NO_MEMORY
 */
int
xp3FuncArrayAddMember(xp3FuncCall *call, xp3ArrayBuilder *builder,
                      const xp3Array *array, size_t index) {
    xp3ArrayWork work = { 0, 0 };
    xp3ErrCode err;

    err = xp3ArrayBuilderAddMember(builder, array, index, &work);
    if (err != XP3_ERR_OK) {
        evalArrayError(call->ev, err, call->node);
        return(-1);
    }
    return(evalArrayWork(call->ev, call->node, &work));
}

/**
 * Finish an array being built, as the result of a call.
 *
 * @param call     the call
 * @param builder  the builder, empty afterwards
 * @returns a sequence of the array, or NULL after recording NO_MEMORY
 */
xp3Value *
xp3FuncArrayFinish(xp3FuncCall *call, xp3ArrayBuilder *builder) {
    return(arrayFinish(call->ev, builder));
}

/**
 * Enter a level of the evaluation's depth, for a function that recurses
 * through nested values, such as fn:deep-equal through maps in maps or
 * arrays in arrays,
 * so that the recursion ends with XPDY0130 at the depth limit instead
 * of overflowing the stack (D75, D88). Each successful call is paired
 * with xp3FuncLeave().
 *
 * @param call  the call
 * @returns 0, or -1 after recording LIMIT
 */
int
xp3FuncEnter(xp3FuncCall *call) {
    return(enterCall(call->ev, call->node));
}

/**
 * Leave a level that xp3FuncEnter() entered.
 *
 * @param call  the call
 */
void
xp3FuncLeave(xp3FuncCall *call) {
    call->ev->depth--;
}

/**
 * Make a sequence of one new atomic value, as a result.
 *
 * @param call    the call
 * @param atomic  the value, whose reference is taken over; NULL for a
 *                failed allocation
 * @returns the sequence, or NULL after recording NO_MEMORY
 */
xp3Value *
xp3FuncAtomic(xp3FuncCall *call, xp3Atomic *atomic) {
    if (atomic == NULL) {
        evalNoMemory(call->ev);
        return(NULL);
    }
    return(evalSingle(call->ev, xp3ItemFromAtomic(atomic)));
}

/**
 * Atomize a sequence (XPath 3.1, 2.4.2).
 *
 * @param call   the call
 * @param value  the sequence, whose reference is taken over
 * @returns the atomic values, or NULL after recording an error
 */
xp3Value *
xp3FuncAtomize(xp3FuncCall *call, xp3Value *value) {
    return(atomize(call->ev, value, call->node));
}

/**
 * Get the string of an xs:string? argument, which the function
 * conversion rules have already made the empty sequence or one
 * xs:string.
 *
 * @param value  the argument
 * @returns the string, borrowed from the value; the empty string for
 *          the empty sequence
 */
const xmlChar *
xp3FuncString(const xp3Value *value) {
    if (xp3ValueCount(value) == 0)
        return(BAD_CAST "");
    return(value->u.single.u.atomic->u.str);
}

/**
 * Find an extension function of the expression being evaluated, which
 * keeps a copy of all of them if it calls fn:function-lookup (D73).
 *
 * @param call       the call
 * @param uri        the namespace URI of the name
 * @param localName  the local name
 * @param arity      the arity
 * @returns the function's info, or NULL if there is none
 */
const xp3FuncInfo *
xp3FuncFindExtension(xp3FuncCall *call, const xmlChar *uri,
                     const xmlChar *localName, int arity) {
    const xp3Expr *expr = call->ev->expr;
    int i;

    if (expr == NULL)
        return(NULL);
    for (i = 0; i < expr->extensionCount; i++) {
        const xp3ExtFunction *func = expr->extensions[i];

        if ((func->info.arity == arity) && xmlStrEqual(func->uri, uri) &&
            xmlStrEqual(BAD_CAST func->info.name, localName))
            return(&func->info);
    }
    return(NULL);
}

/**
 * Make the named function item that a reference to a function with
 * this name and arity gives where the call is evaluated, for
 * fn:function-lookup: it captures the focus and the clock of the call
 * if the function depends on them (XPath 3.1, 3.1.6).
 *
 * @param call   the call
 * @param info   the built-in or extension function, or NULL for a
 *               constructor function
 * @param arity  the arity
 * @param type   the target type of a constructor function, see
 *               xp3ConstructorType(); ignored otherwise
 * @param qname  the name, an xs:QName, which the item keeps a
 *               reference to
 * @returns a sequence of the item, or NULL after recording an error
 */
xp3Value *
xp3FuncNamedItem(xp3FuncCall *call, const xp3FuncInfo *info, int arity,
                 int type, xp3Atomic *qname) {
    xp3FuncItem *func;

    func = newNamedItem(call->ev, info, arity, type, qname->u.qname.uri,
                        qname->u.qname.local, qname->u.qname.prefix, qname);
    if (func == NULL)
        return(NULL);
    return(evalSingle(call->ev, xp3ItemFromFunction(func)));
}

/**
 * Get the function item of a function argument of a higher-order
 * function and check its arity, before the first call, so that a
 * function of the wrong arity is an error also for empty input. The
 * table types such a parameter function(*) (doc/DESIGN.md 6.3); the
 * implementation checks the rest of its typed test: the item's own
 * parameter types are converted by each call, and the result by
 * xp3FuncConvertResult() (D80).
 *
 * @param call      the call
 * @param value     the argument, one item of function(*)
 * @param index     its position, from 1, for messages
 * @param arity     the number of arguments the item must take, or -1
 *                  for any number, which the caller checks
 * @param expected  the typed function test, for messages, such as
 *                  "function(item()) as xs:boolean"
 * @returns the item with a reference, the function item of a map or an
 *          array for one (xp3FuncItemFromMap(), xp3FuncItemFromArray()),
 *          or NULL after recording XPTY0004
 */
xp3FuncItem *
xp3FuncFunctionArg(xp3FuncCall *call, const xp3Value *value, int index,
                   int arity, const char *expected) {
    char name[XP3_NAME_BUF];
    xp3FuncItem *func;
    xp3Item item;

    if (xp3ValueItemAt(value, 0, &item) <= 0) {
        evalNoMemory(call->ev);
        return(NULL);
    }
    /* The argument holds the item */
    xp3ItemUnref(item);
    func = itemFunction(call->ev, item);
    if (func == NULL)
        return(NULL);
    if ((arity >= 0) && (func->arity != arity)) {
        evalError(call->ev, XP3_ERR_XPTY0004, call->node, "argument %d of "
                  "%s is a function of arity %d, where %s is expected",
                  index, callName(call, name, sizeof(name)), func->arity,
                  expected);
        xp3FuncItemUnref(func);
        return(NULL);
    }
    return(func);
}

/**
 * Make an anonymous function item that calls a hidden function
 * (xp3FuncHidden()) with its first argument fixed: a partial
 * application (XPath 3.1, 3.1.5.1) of a named function item without a
 * name, so that fn:function-name gives the empty sequence and the
 * arity and parameter types are those of the other parameters. Counts
 * a step per parameter, as a partial application does.
 *
 * @param call   the call that makes it
 * @param info   the hidden function, of one parameter or more
 * @param first  its first argument, of the type of its first
 *               parameter, which the item takes a reference to
 * @returns the item with one reference, or NULL after recording an
 *          error
 */
xp3FuncItem *
xp3FuncBoundItem(xp3FuncCall *call, const xp3FuncInfo *info,
                 xp3Value *first) {
    xp3Eval *ev = call->ev;
    xp3FuncItem *target;
    xp3FuncItem *func;
    xp3Value **fixed;
    size_t size = (size_t) info->arity * sizeof(xp3Value *);

    if (evalSteps(ev, call->node, (uint64_t) info->arity) < 0)
        return(NULL);
    target = newNamedItem(ev, info, info->arity, 0, NULL, NULL, NULL, NULL);
    if (target == NULL)
        return(NULL);
    target->u.named.prefix = NULL;
    fixed = xmlMalloc(size);
    if (fixed == NULL) {
        evalNoMemory(ev);
        xp3FuncItemUnref(target);
        return(NULL);
    }
    memset(fixed, 0, size);
    func = newFuncItem(ev, XP3_FUNC_ITEM_PARTIAL, ev->expr, info->arity - 1);
    if (func == NULL) {
        xmlFree(fixed);
        xp3FuncItemUnref(target);
        return(NULL);
    }
    fixed[0] = xp3ValueRef(first);
    func->u.partial.target = target;
    func->u.partial.args = fixed;
    return(func);
}

/* Call a function item from a call of a built-in or extension
 * function, with extra levels of the depth besides that of
 * callItem(), see xp3FuncCallItem() */
static xp3Value *
callItemFrom(xp3FuncCall *call, xp3FuncItem *func, xp3Value **args,
             int count, unsigned int extra) {
    xp3Eval *ev = call->ev;
    xp3Value *result;

    if (count != func->arity) {
        releaseArgs(args, count);
        evalError(ev, XP3_ERR_XPTY0004, call->node, "a function of arity "
                  "%d is called with %d arguments", func->arity, count);
        return(NULL);
    }
    if (evalCount(ev, call->node) < 0) {
        releaseArgs(args, count);
        return(NULL);
    }
    if ((extra > 0) && (enterCall(ev, call->node) < 0)) {
        releaseArgs(args, count);
        return(NULL);
    }
    result = callItem(ev, func, args, call->node);
    if (extra > 0)
        ev->depth--;
    return(result);
}

/**
 * Call a function item from the implementation of a higher-order
 * function, as a dynamic call would (XPath 3.1, 3.1.5.1): the
 * arguments are converted to the item's parameter types and its value
 * to its result type. The call counts a step and two levels of the
 * depth, that of callItem() and one for the frames of the higher-order
 * function, which are part of each level of a recursion through it:
 * with the level of the call of the higher-order function, each call
 * of the item takes three (D75, doc/DESIGN.md 7.3). Calls of other
 * expressions' items go through callInContext() as anywhere else.
 *
 * @param call   the call of the higher-order function
 * @param func   the item, which the caller keeps alive
 * @param args   the arguments, whose references are taken over; the
 *               array stays the caller's
 * @param count  their number, func->arity
 * @returns the value, or NULL after recording an error
 */
xp3Value *
xp3FuncCallItem(xp3FuncCall *call, xp3FuncItem *func, xp3Value **args,
                int count) {
    return(callItemFrom(call, func, args, count, 1));
}

/**
 * Convert the value of a call of a function item to the result type of
 * the typed function test its higher-order function expects, by the
 * function conversion rules (XPath 3.1, 3.1.5.2), as wrapping the item
 * in a coerced function would (D74, D80): an xs:untypedAtomic is cast,
 * so an untyped 'true' is an xs:boolean, and a value of another type
 * or length is XPTY0004, which names the item.
 *
 * @param call   the call of the higher-order function
 * @param func   the item called
 * @param value  the value, whose reference is taken over
 * @param type   the expected type
 * @returns the converted value, or NULL after recording an error
 */
xp3Value *
xp3FuncConvertResult(xp3FuncCall *call, const xp3FuncItem *func,
                     xp3Value *value, const xp3FuncType *type) {
    xp3FuncCall result;

    result.ev = call->ev;
    result.node = call->node;
    result.func = func;
    return(convertArgument(&result, value, type, 0, call->node));
}

/*
 * The call interface of extension functions (xpath3.h)
 */

/**
 * Raise an error from the implementation of an extension function, as
 * fn:error does, at the position of the call; the implementation then
 * returns NULL. Only the first error of a call counts.
 *
 * @param call       the call
 * @param uri        the namespace of the error code, NULL for the err
 *                   namespace (http://www.w3.org/2005/xqt-errors), so
 *                   standard codes such as FORG0001 need no URI
 * @param localName  the local name of the code, NULL for err:FOER0000
 * @param message    the message, may be NULL
 */
void
xp3FunctionError(xp3FunctionCall *call, const xmlChar *uri,
                 const xmlChar *localName, const xmlChar *message) {
    const xmlChar *ns;

    if (call == NULL)
        return;
    if (uri != NULL)
        ns = uri;
    else
        ns = BAD_CAST XP3_ERR_NS;
    xp3FuncUserError(&call->base, ns, localName, message);
}

/**
 * Get the per-evaluation data of a call of an extension function.
 *
 * A call with constant arguments to a function registered with
 * #XP3_FUNCTION_DETERMINISTIC may be evaluated while compiling, where
 * there is no dynamic context, and gets NULL.
 *
 * @param call  the call
 * @returns the pointer set with xp3SetDynamicContextUserData() on the
 *          dynamic context of the evaluation, or NULL
 */
void *
xp3FunctionUserData(xp3FunctionCall *call) {
    if (call == NULL)
        return(NULL);
    return(call->base.ev->userData);
}

/* Binary operators other than and and or */
static XP3_NOINLINE xp3Value *
evalBinary(xp3Eval *ev, const xp3AstNode *node) {
    switch (node->op) {
        case XP3_OP_OR:
        case XP3_OP_AND:
            return(evalLogical(ev, node));
        case XP3_OP_GEN_EQ:
        case XP3_OP_GEN_NE:
        case XP3_OP_GEN_LT:
        case XP3_OP_GEN_LE:
        case XP3_OP_GEN_GT:
        case XP3_OP_GEN_GE:
            return(evalGeneralComparison(ev, node));
        case XP3_OP_VAL_EQ:
        case XP3_OP_VAL_NE:
        case XP3_OP_VAL_LT:
        case XP3_OP_VAL_LE:
        case XP3_OP_VAL_GT:
        case XP3_OP_VAL_GE:
            return(evalValueComparison(ev, node));
        case XP3_OP_IS:
        case XP3_OP_PRECEDES:
        case XP3_OP_FOLLOWS:
            return(evalNodeComparison(ev, node));
        case XP3_OP_RANGE:
            return(evalRange(ev, node));
        case XP3_OP_ADD:
        case XP3_OP_SUB:
        case XP3_OP_MUL:
        case XP3_OP_DIV:
        case XP3_OP_IDIV:
        case XP3_OP_MOD:
            return(evalArithmetic(ev, node));
        case XP3_OP_UNION:
        case XP3_OP_INTERSECT:
        case XP3_OP_EXCEPT:
            return(evalSetOperation(ev, node));
        case XP3_OP_CONCAT:
            return(evalConcat(ev, node));
        case XP3_OP_SIMPLE_MAP:
            return(evalSimpleMap(ev, node));
        default:
            return(evalUnsupported(ev, node));
    }
}

/*
 * Dispatch
 */

/*
 * While folding, check the size of a single atomic value an expression
 * made; sequences of more items were checked by their builders. A
 * constant, a variable or the context item only returns a value made
 * and checked before. Returns 0, or -1 if the value is larger than
 * ev->maxBytes.
 */
static int
evalCheckSize(xp3Eval *ev, const xp3AstNode *node, const xp3Value *value) {
    size_t size;

    if ((node->kind == XP3_AST_CONSTANT) || (node->kind == XP3_AST_VARREF) ||
        (node->kind == XP3_AST_CONTEXT_ITEM) ||
        (value->shape != XP3_SEQ_SINGLE) ||
        (value->u.single.kind != XP3_ITEM_ATOMIC))
        return(0);
    size = xp3AtomicSize(value->u.single.u.atomic, ev->maxBytes);
    if (size > ev->maxBytes) {
        evalError(ev, XP3_ERR_LIMIT, node, "a value would have more than "
                  "%lu bytes", (unsigned long) ev->maxBytes);
        return(-1);
    }
    return(evalSteps(ev, node, size / XP3_BYTES_PER_STEP));
}

static xp3Value *
evalNode(xp3Eval *ev, const xp3AstNode *node);

static xp3Value *
evalExpr(xp3Eval *ev, const xp3AstNode *node) {
    xp3Value *value = evalNode(ev, node);

    if ((value != NULL) && (ev->maxBytes > 0) &&
        (evalCheckSize(ev, node, value) < 0)) {
        xp3ValueUnref(value);
        return(NULL);
    }
    return(value);
}

/* The handlers are XP3_NOINLINE, so that each level of the recursion
 * takes the frame of its own handler, not of all of them. */
static xp3Value *
evalKind(xp3Eval *ev, const xp3AstNode *node) {
    switch (node->kind) {
        case XP3_AST_CONSTANT:
            /* A constant's count never changes, so this writes nothing.
             * The caller's limit holds for constants too. */
            if ((node->value->shape == XP3_SEQ_ARRAY) &&
                (node->value->u.array.count > ev->maxItems)) {
                evalBuildError(ev, XP3_ERR_LIMIT, node);
                return(NULL);
            }
            return(xp3ValueRef(node->value));
        case XP3_AST_INTEGER:
        case XP3_AST_DECIMAL:
        case XP3_AST_DOUBLE:
        case XP3_AST_STRING:
            return(evalLiteral(ev, node));
        case XP3_AST_VARREF:
            return(evalVarRef(ev, node));
        case XP3_AST_CONTEXT_ITEM:
            return(evalContextItem(ev, node));
        case XP3_AST_SEQUENCE:
            return(evalSequence(ev, node));
        case XP3_AST_EMPTY_SEQUENCE:
            return(xp3ValueEmpty());
        case XP3_AST_FOR:
            return(evalFor(ev, node));
        case XP3_AST_LET:
            return(evalLet(ev, node));
        case XP3_AST_SOME:
        case XP3_AST_EVERY:
            return(evalQuantified(ev, node));
        case XP3_AST_IF:
            return(evalIf(ev, node));
        case XP3_AST_BINARY:
            return(evalBinary(ev, node));
        case XP3_AST_UNARY:
            return(evalUnary(ev, node));
        case XP3_AST_CAST_AS:
        case XP3_AST_CASTABLE_AS:
            return(evalCast(ev, node));
        case XP3_AST_INSTANCE_OF:
            return(evalInstanceOf(ev, node));
        case XP3_AST_TREAT_AS:
            return(evalTreatAs(ev, node));
        case XP3_AST_PATH:
            return(evalPath(ev, node));
        case XP3_AST_STEP:
            return(evalStep(ev, node));
        case XP3_AST_FILTER:
            return(evalFilter(ev, node));
        case XP3_AST_FUNCTION_CALL:
        case XP3_AST_ARROW:
            return(evalCall(ev, node));
        case XP3_AST_NAMED_FUNCTION_REF:
            return(evalFunctionRef(ev, node));
        case XP3_AST_INLINE_FUNCTION:
            return(evalInlineFunction(ev, node));
        case XP3_AST_MAP:
            return(evalMap(ev, node));
        case XP3_AST_ARRAY_SQUARE:
            return(evalArraySquare(ev, node));
        case XP3_AST_ARRAY_CURLY:
            return(evalArrayCurly(ev, node));
        case XP3_AST_UNARY_LOOKUP:
            return(evalUnaryLookup(ev, node));
        default:
            return(evalUnsupported(ev, node));
    }
}

/*
 * Evaluate a node. Every recursion of the evaluator goes through here,
 * so this is where its nesting is counted, against the limit of
 * xp3SetMaxDepth(), which keeps it within the stack.
 */
static xp3Value *
evalNode(xp3Eval *ev, const xp3AstNode *node) {
    xp3Value *value;

    if (ev->depth >= ev->maxDepth) {
        evalError(ev, XP3_ERR_LIMIT, node, "the evaluation needs more "
                  "than %u levels of nesting", ev->maxDepth);
        return(NULL);
    }
    if (evalCount(ev, node) < 0)
        return(NULL);
    ev->depth++;
    value = evalKind(ev, node);
    ev->depth--;
    return(value);
}

/*
 * Evaluating
 */

/* Take the limits and what the application provides from the dynamic
 * context, and the static context and slots from the expression.
 * Returns 0 or -1. */
static int
evalSetupContexts(xp3Eval *ev, const xp3Expr *expr,
                  const xp3DynamicContext *ctx) {
    ev->maxItems = (ctx != NULL) ? ctx->maxSequenceLength :
                                   XP3_MAX_SEQUENCE_ITEMS;
    ev->maxOperations = (ctx != NULL) ? ctx->maxOperations : 0;
    ev->maxDepth = (ctx != NULL) ? ctx->maxDepth : XP3_DEFAULT_MAX_DEPTH;
    ev->userData = (ctx != NULL) ? ctx->userData : NULL;
    ev->expr = expr;
    ev->level = XP3_XPATH_31;
    ev->clock.available = 1;
    /* The function item of a map or an array has no expression, and
     * needs none: it exists at level 3.1 only */
    if (expr != NULL) {
        ev->level = expr->level;
        ev->namespaces = expr->namespaces;
        ev->baseUri = expr->baseUri;
        ev->decimalFormats = expr->decimalFormats;
    }
    if (ctx != NULL) {
        ev->traceFunc = ctx->traceFunc;
        ev->traceData = ctx->traceData;
        ev->docResolver = ctx->docResolver;
        ev->docResolverData = ctx->docResolverData;
        ev->textResolver = ctx->textResolver;
        ev->textResolverData = ctx->textResolverData;
        if (ctx->environment != NULL)
            ev->environment = xp3EnvironmentRef(ctx->environment);
        ev->clock.source = ctx->clockSource;
    }
    if ((expr != NULL) && (expr->slotCount > 0)) {
        ev->slots = xmlMalloc((size_t) expr->slotCount * sizeof(xp3Value *));
        if (ev->slots == NULL) {
            evalNoMemory(ev);
            return(-1);
        }
        memset(ev->slots, 0, (size_t) expr->slotCount * sizeof(xp3Value *));
        ev->slotCount = expr->slotCount;
    }
    return(0);
}

/* Set up an evaluation of an expression: bind the declared variables
 * to the values in the dynamic context, and set the focus to its
 * context node. Returns 0 or -1. */
static int
evalSetup(xp3Eval *ev, const xp3Expr *expr, const xp3DynamicContext *ctx) {
    int i;

    if (evalSetupContexts(ev, expr, ctx) < 0)
        return(-1);
    if (ctx != NULL) {
        ev->clock.hasNow = ctx->hasCurrentDateTime;
        ev->clock.now = ctx->currentDateTime;
        ev->clock.hasTimezone = ctx->hasImplicitTimezone;
        ev->clock.timezone = ctx->implicitTimezone;
    }
    if ((ctx != NULL) && (ctx->contextNode != NULL)) {
        /* Mapped now, not when it was set: text may have been added
         * before it or removed since, which moves its run's node */
        xmlNodePtr canonical = xp3NodeCanonical(ctx->contextNode);

        if (canonical == NULL) {
            evalError(ev, XP3_ERR_XPDY0002, NULL, "the context node is "
                      "no longer part of the XDM tree");
            return(-1);
        }
        /* Borrowed, as the focus is: the application keeps a node of
         * a tree the library built alive while it is the context
         * node */
        ev->focus.item.kind = XP3_ITEM_NODE;
        ev->focus.item.u.node = canonical;
        ev->focus.present = 1;
        ev->focus.position = 1;
        ev->focus.size = 1;
    }

    for (i = 0; i < expr->variableCount; i++) {
        const xp3ExprVariable *var = &expr->variables[i];
        int j;

        for (j = 0; (ctx != NULL) && (j < ctx->variableCount); j++) {
            const xp3BoundVariable *bound = &ctx->variables[j];

            if (xmlStrEqual(bound->uri, var->uri) &&
                xmlStrEqual(bound->localName, var->localName)) {
                ev->slots[var->slot] = xp3ValueRef(bound->value);
                break;
            }
        }
        if (ev->slots[var->slot] == NULL) {
            if (var->uri != NULL)
                evalError(ev, XP3_ERR_XPDY0002, NULL, "no value is bound "
                          "to the variable $Q{%s}%s",
                          (const char *) var->uri,
                          (const char *) var->localName);
            else
                evalError(ev, XP3_ERR_XPDY0002, NULL, "no value is bound "
                          "to the variable $%s",
                          (const char *) var->localName);
            return(-1);
        }
    }
    return(0);
}

/* Release the trees the evaluation built. The trees whose nodes the
 * result holds stay. */
static void
releaseTrees(xp3Eval *ev) {
    size_t i;

    for (i = 0; i < ev->treeCount; i++)
        xp3TreeUnref(ev->trees[i]);
    xmlFree(ev->trees);
    ev->trees = NULL;
    ev->treeCount = 0;
    ev->treeCap = 0;
}

static void
evalCleanup(xp3Eval *ev) {
    int i;

    for (i = 0; i < ev->slotCount; i++)
        xp3ValueUnref(ev->slots[i]);
    xmlFree(ev->slots);
    xp3DocOrderFree(ev->order);
    xp3RegexCacheFree(ev->regexes);
    xp3DocCacheFree(ev->docs);
    xp3TextCacheFree(ev->texts);
    xp3EnvironmentUnref(ev->environment);
    releaseTrees(ev);
}

/**
 * Evaluate a compiled expression.
 *
 * The dynamic context gives the context node and the values of the
 * variables the expression was compiled with; each of those variables
 * needs a value. Node identity and document order are those of the
 * libxml2 tree as it is during the evaluation, which must not change
 * it. The documents must outlive the result, which refers to their
 * nodes.
 *
 * Threads can evaluate one compiled expression at the same time, each
 * with a dynamic context of its own: contexts and sequences are
 * reference counted without locks, so each belongs to one thread at a
 * time.
 *
 * @param expr   the compiled expression
 * @param ctx    the dynamic context, or NULL for none: no context item
 *               and no variables
 * @param error  where to store the error, or NULL. It is set to NULL
 *               on success, and must be freed with xp3ErrorFree()
 *               otherwise.
 * @returns the result, to be freed with xp3FreeSequence(), or NULL on
 *          error or if expr is NULL
 */
xp3Sequence *
xp3Evaluate(const xp3Expr *expr, xp3DynamicContext *ctx, xp3Error **error) {
    xp3Value *result = NULL;
    xp3Eval ev;

    if (error != NULL)
        *error = NULL;
    if (expr == NULL)
        return(NULL);
    memset(&ev, 0, sizeof(ev));
    if (evalSetup(&ev, expr, ctx) == 0)
        result = evalExpr(&ev, expr->ast->root);
    evalCleanup(&ev);

    /* The result outlives the expression, its constants included */
    if (result != NULL) {
        result = xp3ValueDetach(result);
        if (result == NULL)
            evalNoMemory(&ev);
    }

    if ((result == NULL) && (ev.err == NULL))
        evalNoMemory(&ev);
    if (result != NULL) {
        xp3ErrorFree(ev.err);
    } else if (error != NULL) {
        *error = ev.err;
    } else {
        xp3ErrorFree(ev.err);
    }
    return(result);
}

/**
 * Evaluate a compiled expression to its effective boolean value
 * (XPath 3.1, 2.4.3), as the test of an if expression does: false for
 * the empty sequence, true for nodes, and the boolean value of a
 * single boolean, string or number.
 *
 * @param expr   the compiled expression
 * @param ctx    the dynamic context, or NULL for none
 * @param error  where to store the error, or NULL, as for xp3Evaluate()
 * @returns 1 for true, 0 for false, or -1 on error, such as FORG0006
 *          for a sequence without an effective boolean value
 */
int
xp3EvaluateBoolean(const xp3Expr *expr, xp3DynamicContext *ctx,
                   xp3Error **error) {
    xp3Value *value = xp3Evaluate(expr, ctx, error);
    const xp3AstNode *root;
    xp3ErrCode err;
    int result;

    if (value == NULL)
        return(-1);
    err = xp3EffectiveBoolean(value, &result);
    xp3ValueUnref(value);
    if (err == XP3_ERR_OK)
        return(result);
    if (error != NULL) {
        root = expr->ast->root;
        if (err == XP3_ERR_FORG0006)
            *error = xp3ErrorNew(err, root->line, root->column,
                                 "the result has no effective boolean "
                                 "value");
        else
            *error = xp3ErrorNoMemory();
    }
    return(-1);
}

/**
 * Evaluate a subexpression on its own, as constant folding does: no
 * focus, no dynamic context, and a budget of steps and items. The
 * nesting has the default limit, which no expression that compiles
 * reaches (XP3_DEFAULT_MAX_DEPTH). Without a dynamic context there is
 * no implicit timezone and no clock, so whatever needs them fails with
 * NEEDS_CONTEXT and isn't folded. The subexpression may bind
 * variables of its own, which need slots: the caller lends an array of
 * them, all NULL, and gets it back so.
 *
 * @param node           the subexpression
 * @param slots          the slots of the whole expression, all NULL
 * @param slotCount      their number
 * @param level          the language level
 * @param namespaces     the namespaces the expression keeps, or NULL
 * @param decimalFormats the decimal formats it keeps, or NULL
 * @param maxOperations  the most steps, see evalCount()
 * @param maxItems       the most items of any sequence built
 * @param maxBytes       the most bytes of any value made, see
 *                       xp3AtomicSize(); 0 for no limit
 * @param value          set to the value, with one reference
 * @param operations     set to the steps taken
 * @returns XP3_ERR_OK, or the code of the error evaluating raised
 */
xp3ErrCode
xp3EvalConstant(const xp3AstNode *node, xp3Value **slots, int slotCount,
                xp3LanguageLevel level,
                const xp3StaticNamespaces *namespaces,
                const xp3DecimalFormats *decimalFormats,
                uint64_t maxOperations, size_t maxItems, size_t maxBytes,
                xp3Value **value, uint64_t *operations) {
    xp3ErrCode ret = XP3_ERR_OK;
    xp3Eval ev;

    *value = NULL;
    memset(&ev, 0, sizeof(ev));
    ev.level = level;
    ev.namespaces = namespaces;
    ev.decimalFormats = decimalFormats;
    ev.maxItems = maxItems;
    ev.maxBytes = maxBytes;
    ev.maxOperations = maxOperations;
    ev.maxDepth = XP3_DEFAULT_MAX_DEPTH;
    ev.slots = slots;
    ev.slotCount = slotCount;
    *value = evalExpr(&ev, node);
    *operations = ev.operations;
    if (*value == NULL)
        ret = (ev.err != NULL) ? ev.err->code : XP3_ERR_NO_MEMORY;

    /* The slots are lent: bindings restored them, and they stay */
    ev.slots = NULL;
    ev.slotCount = 0;
    evalCleanup(&ev);
    xp3ErrorFree(ev.err);
    return(ret);
}

/*
 * Sequences
 */

/**
 * Create a sequence of nodes, in the order given. Any libxml2 node of
 * a run of adjacent text nodes stands for the whole run. The nodes are
 * mapped to the XDM nodes they stand for now: unlike the context node,
 * the sequence is a snapshot, to be created again after a change to
 * the text around a node in it. A node of a tree the library built
 * keeps its tree alive while the sequence lives, so the sequence may
 * outlive the one the node came from.
 *
 * @param nodes  the nodes, may be NULL if count is 0
 * @param count  the number of nodes
 * @returns the sequence, to be freed with xp3FreeSequence(), or NULL
 *          if a node is not part of the XDM tree, there are more than
 *          10 million nodes, or memory allocation failed
 */
xp3Sequence *
xp3NewNodeSequence(xmlNodePtr *nodes, size_t count) {
    xp3SeqBuilder builder;
    size_t i;

    if ((nodes == NULL) && (count > 0))
        return(NULL);
    xp3SeqBuilderInit(&builder);
    for (i = 0; i < count; i++) {
        xmlNodePtr canonical = xp3NodeCanonical(nodes[i]);

        if ((canonical == NULL) ||
            (xp3SeqBuilderAdd(&builder, xp3ItemFromNode(canonical)) !=
             XP3_ERR_OK)) {
            xp3SeqBuilderClear(&builder);
            return(NULL);
        }
    }
    return(xp3SeqBuilderFinish(&builder));
}

/*
 * Add a new atomic value to a sequence being built. A NULL value is a
 * failed allocation. On failure the builder is cleared.
 */
static int
builderAddAtomic(xp3SeqBuilder *builder, xp3Atomic *atomic) {
    if ((atomic == NULL) ||
        (xp3SeqBuilderAdd(builder, xp3ItemFromAtomic(atomic)) !=
         XP3_ERR_OK)) {
        xp3SeqBuilderClear(builder);
        return(-1);
    }
    return(0);
}

/**
 * Create a sequence of xs:string values, in the order given.
 *
 * @param strs   the strings in UTF-8, may be NULL if count is 0
 * @param count  the number of strings
 * @returns the sequence, to be freed with xp3FreeSequence(), or NULL
 *          if a string is NULL or not valid UTF-8, there are more than
 *          10 million strings, or memory allocation failed
 */
xp3Sequence *
xp3NewStringSequence(const xmlChar **strs, size_t count) {
    xp3SeqBuilder builder;
    size_t i;

    if (((strs == NULL) && (count > 0)) || (count > XP3_MAX_SEQUENCE_ITEMS))
        return(NULL);
    xp3SeqBuilderInit(&builder);
    for (i = 0; i < count; i++) {
        if ((strs[i] == NULL) || (!xmlCheckUTF8(strs[i]))) {
            xp3SeqBuilderClear(&builder);
            return(NULL);
        }
        if (builderAddAtomic(&builder, xp3AtomicNewString(
                XP3_TYPE_STRING, strs[i],
                strlen((const char *) strs[i]))) < 0)
            return(NULL);
    }
    return(xp3SeqBuilderFinish(&builder));
}

/**
 * Create a sequence of xs:integer values, in the order given.
 *
 * @param values  the integers, may be NULL if count is 0
 * @param count   the number of integers
 * @returns the sequence, to be freed with xp3FreeSequence(), or NULL
 *          if values is NULL, there are more than 10 million values,
 *          or memory allocation failed
 */
xp3Sequence *
xp3NewIntegerSequence(const int64_t *values, size_t count) {
    xp3SeqBuilder builder;
    size_t i;

    if (((values == NULL) && (count > 0)) || (count > XP3_MAX_SEQUENCE_ITEMS))
        return(NULL);
    xp3SeqBuilderInit(&builder);
    for (i = 0; i < count; i++) {
        if (builderAddAtomic(&builder, xp3AtomicNewInteger(values[i])) < 0)
            return(NULL);
    }
    return(xp3SeqBuilderFinish(&builder));
}

/**
 * Create a sequence of xs:double values, in the order given. NaN and
 * the infinities are allowed.
 *
 * @param values  the doubles, may be NULL if count is 0
 * @param count   the number of doubles
 * @returns the sequence, to be freed with xp3FreeSequence(), or NULL
 *          if values is NULL, there are more than 10 million values,
 *          or memory allocation failed
 */
xp3Sequence *
xp3NewDoubleSequence(const double *values, size_t count) {
    xp3SeqBuilder builder;
    size_t i;

    if (((values == NULL) && (count > 0)) || (count > XP3_MAX_SEQUENCE_ITEMS))
        return(NULL);
    xp3SeqBuilderInit(&builder);
    for (i = 0; i < count; i++) {
        if (builderAddAtomic(&builder, xp3AtomicNewDouble(values[i])) < 0)
            return(NULL);
    }
    return(xp3SeqBuilderFinish(&builder));
}

/**
 * Create a sequence of xs:boolean values, in the order given: 0 is
 * false, anything else true.
 *
 * @param values  the booleans, may be NULL if count is 0
 * @param count   the number of booleans
 * @returns the sequence, to be freed with xp3FreeSequence(), or NULL
 *          if values is NULL, there are more than 10 million values,
 *          or memory allocation failed
 */
xp3Sequence *
xp3NewBooleanSequence(const int *values, size_t count) {
    xp3SeqBuilder builder;
    size_t i;

    if (((values == NULL) && (count > 0)) || (count > XP3_MAX_SEQUENCE_ITEMS))
        return(NULL);
    xp3SeqBuilderInit(&builder);
    for (i = 0; i < count; i++) {
        if (builderAddAtomic(&builder, xp3AtomicNewBoolean(values[i])) < 0)
            return(NULL);
    }
    return(xp3SeqBuilderFinish(&builder));
}

/**
 * Create a sequence of atomic values of any built-in type, such as
 * xs:decimal or xs:untypedAtomic, which the other constructors can't
 * make: each lexical form is cast to the type as from xs:string
 * (F&O 3.1, 19.2), so whitespace is handled as the type's facets say.
 * Casting to xs:QName is not implemented yet and raises UNSUPPORTED.
 *
 * @param type      the type of all values, not xs:anyAtomicType or
 *                  xs:NOTATION, which are abstract
 * @param lexicals  their lexical forms in UTF-8, may be NULL if count
 *                  is 0
 * @param count     the number of values
 * @param error     where to store the error, or NULL. It is set to NULL
 *                  on success, and must be freed with xp3ErrorFree()
 *                  otherwise.
 * @returns the sequence, to be freed with xp3FreeSequence(), or NULL on
 *          error: the error of the cast for an invalid value, such as
 *          FORG0001, or NO_MEMORY. An unknown or abstract type, a NULL
 *          array or string, a string that isn't UTF-8, or more than 10
 *          million values return NULL without an error.
 */
xp3Sequence *
xp3NewAtomicSequence(xp3AtomicType type, const xmlChar **lexicals,
                     size_t count, xp3Error **error) {
    xp3SeqBuilder builder;
    xp3Value *seq;
    size_t i;

    if (error != NULL)
        *error = NULL;
    if (((unsigned) type >= XP3_TYPE_COUNT) || xp3TypeIsAbstract(type) ||
        ((lexicals == NULL) && (count > 0)) ||
        (count > XP3_MAX_SEQUENCE_ITEMS))
        return(NULL);
    xp3SeqBuilderInit(&builder);
    for (i = 0; i < count; i++) {
        xp3Atomic *str;
        xp3Atomic *value = NULL;
        xp3ErrCode err;

        if ((lexicals[i] == NULL) || (!xmlCheckUTF8(lexicals[i]))) {
            xp3SeqBuilderClear(&builder);
            return(NULL);
        }
        str = xp3AtomicNewString(XP3_TYPE_STRING, lexicals[i],
                                 strlen((const char *) lexicals[i]));
        err = (str != NULL) ? xp3CastAtomic(str, type, &value) :
                              XP3_ERR_NO_MEMORY;
        xp3AtomicUnref(str);
        if (err == XP3_ERR_OK) {
            if (builderAddAtomic(&builder, value) == 0)
                continue;
            err = XP3_ERR_NO_MEMORY;
        } else {
            xp3SeqBuilderClear(&builder);
        }
        if (error == NULL)
            return(NULL);
        if (err == XP3_ERR_NO_MEMORY)
            *error = xp3ErrorNoMemory();
        else if (err == XP3_ERR_UNSUPPORTED)
            *error = xp3ErrorNew(err, 0, 0, "casting to xs:%s is not "
                                 "implemented yet",
                                 (const char *) xp3TypeLocalName(type));
        else
            *error = xp3ErrorNew(err, 0, 0, "\"%.40s\" is not a valid "
                                 "xs:%s", (const char *) lexicals[i],
                                 (const char *) xp3TypeLocalName(type));
        return(NULL);
    }
    seq = xp3SeqBuilderFinish(&builder);
    if ((seq == NULL) && (error != NULL))
        *error = xp3ErrorNoMemory();
    return(seq);
}

/**
 * Release a sequence. NULL is ignored.
 *
 * @param seq  the sequence
 */
void
xp3FreeSequence(xp3Sequence *seq) {
    xp3ValueUnref(seq);
}

/**
 * Keep a sequence beyond the call it was passed to: an extension
 * function returns its argument this way, and a binding keeps one.
 *
 * Usually this adds a reference and returns seq itself. A sequence
 * that is, or holds values of, a constant that compiling folded is
 * shared by every evaluation and lives only as long as its expression,
 * so for it this returns a copy with a reference of its own. Either
 * way, keep the pointer this returns, not seq, and release it with
 * xp3FreeSequence().
 *
 * @param seq  the sequence, may be NULL
 * @returns seq with a reference added, a copy of it, or NULL if seq is
 *          NULL or memory allocation failed
 */
xp3Sequence *
xp3SequenceRef(xp3Sequence *seq) {
    if (seq == NULL)
        return(NULL);
    return(xp3ValueDetach(xp3ValueRef(seq)));
}

/**
 * Get the number of items in a sequence.
 *
 * @param seq  the sequence
 * @returns the number of items, 0 for NULL. A range of integers too
 *          long for size_t, as (1 to 9999999999) on a 32-bit system,
 *          gives SIZE_MAX.
 */
size_t
xp3SequenceLength(const xp3Sequence *seq) {
    uint64_t count = xp3ValueCount(seq);

    return((count > SIZE_MAX) ? SIZE_MAX : (size_t) count);
}

/**
 * Get the kind of an item.
 *
 * @param seq    the sequence
 * @param index  the 0-based position of the item
 * @returns an xp3ItemKind, or -1 if there is no such item
 */
int
xp3SequenceItemKind(const xp3Sequence *seq, size_t index) {
    xp3Item item;
    int found;

    if (index >= xp3ValueCount(seq))
        return(-1);
    if (seq->shape == XP3_SEQ_RANGE)
        return(XP3_ITEM_ATOMIC);
    found = xp3ValueItemAt(seq, index, &item);
    if (found <= 0)
        return(-1);
    xp3ItemUnref(item);
    return(item.kind);
}

/**
 * Get a node of a sequence. A node of a tree that fn:analyze-string,
 * fn:json-to-xml, fn:parse-xml or fn:parse-xml-fragment built stays
 * valid while the sequence lives, and must be neither changed nor
 * freed; keep the sequence, or one from xp3NewNodeSequence(), as long
 * as the node is used.
 *
 * @param seq    the sequence
 * @param index  the 0-based position of the item
 * @returns the node, or NULL if the item is not a node or there is no
 *          such item
 */
xmlNodePtr
xp3SequenceNode(const xp3Sequence *seq, size_t index) {
    xp3Item item;

    if ((xp3SequenceItemKind(seq, index) != XP3_ITEM_NODE) ||
        (xp3ValueItemAt(seq, index, &item) <= 0))
        return(NULL);
    /* The sequence keeps the node's tree */
    xp3ItemUnref(item);
    return(item.u.node);
}

/**
 * Get the string value of an item: of a node (XDM 3.1, 5.12), or of
 * an atomic value as cast to xs:string. For xs:integer, xs:decimal and
 * the types derived from them the string is exact and never uses
 * exponent notation (F&O 3.1, 19.1.1), so this is how to read
 * integers outside the range of int64_t and decimals exactly.
 *
 * @param seq    the sequence
 * @param index  the 0-based position of the item
 * @returns the string, to be freed with xmlFree(), or NULL if there is
 *          no such item, it is a function, map or array, or memory
 *          allocation failed
 */
xmlChar *
xp3SequenceStringValue(const xp3Sequence *seq, size_t index) {
    xmlChar *str = NULL;
    xp3Item item;

    if ((index >= xp3ValueCount(seq)) ||
        (xp3ValueItemAt(seq, index, &item) <= 0))
        return(NULL);
    if (item.kind == XP3_ITEM_NODE) {
        if (xp3NodeStringValue(item.u.node, &str, NULL) != XP3_ERR_OK)
            str = NULL;
    } else if (item.kind == XP3_ITEM_ATOMIC) {
        str = xp3AtomicToString(item.u.atomic);
    }
    xp3ItemUnref(item);
    return(str);
}

/*
 * Get an atomic item with a reference the caller releases, or NULL if
 * the item is not atomic, there is no such item, or memory allocation
 * failed.
 */
static xp3Atomic *
sequenceAtomic(const xp3Sequence *seq, size_t index) {
    xp3Item item;

    if ((index >= xp3ValueCount(seq)) ||
        (xp3ValueItemAt(seq, index, &item) <= 0))
        return(NULL);
    if (item.kind != XP3_ITEM_ATOMIC) {
        xp3ItemUnref(item);
        return(NULL);
    }
    return(item.u.atomic);
}

/**
 * Get the type of an atomic item, such as XP3_TYPE_INTEGER for 42.
 *
 * @param seq    the sequence
 * @param index  the 0-based position of the item
 * @returns an xp3AtomicType, or -1 if the item is not atomic or there
 *          is no such item
 */
int
xp3SequenceAtomicType(const xp3Sequence *seq, size_t index) {
    xp3Atomic *atomic;
    int type;

    if (index >= xp3ValueCount(seq))
        return(-1);
    if (seq->shape == XP3_SEQ_RANGE)
        return(XP3_TYPE_INTEGER);
    atomic = sequenceAtomic(seq, index);
    if (atomic == NULL)
        return(-1);
    type = atomic->type;
    xp3AtomicUnref(atomic);
    return(type);
}

/**
 * Get an item of type xs:integer, or a type derived from it, as an
 * int64_t. Integers have arbitrary precision: one outside the range of
 * int64_t is read exactly with xp3SequenceStringValue().
 *
 * @param seq    the sequence
 * @param index  the 0-based position of the item
 * @param value  set to the integer on success, unchanged otherwise
 * @returns 0 on success, 1 if the integer is outside the range of
 *          int64_t, or -1 if the item is not an integer, there is no
 *          such item, or value is NULL
 */
int
xp3SequenceInteger(const xp3Sequence *seq, size_t index, int64_t *value) {
    xp3Atomic *atomic;
    int ret = -1;

    if ((value == NULL) || (index >= xp3ValueCount(seq)))
        return(-1);
    if (seq->shape == XP3_SEQ_RANGE) {
        *value = (int64_t) ((uint64_t) seq->u.range.first + index);
        return(0);
    }
    atomic = sequenceAtomic(seq, index);
    if (atomic == NULL)
        return(-1);
    if (xp3TypeIsInteger(atomic->type))
        ret = (xp3DecimalToInt64(atomic->u.dec, value) == 0) ? 0 : 1;
    xp3AtomicUnref(atomic);
    return(ret);
}

/**
 * Get a numeric item as a double: xs:double, xs:float, xs:decimal and
 * the integer types, rounded to the nearest double as a cast to
 * xs:double does (F&O 3.1, 19.1.2.2). NaN and the infinities are
 * returned as such.
 *
 * @param seq    the sequence
 * @param index  the 0-based position of the item
 * @param value  set to the number on success, unchanged otherwise
 * @returns 0 on success, or -1 if the item is not numeric, there is no
 *          such item, value is NULL, or memory allocation failed
 */
int
xp3SequenceDouble(const xp3Sequence *seq, size_t index, double *value) {
    xp3Atomic *atomic;
    xp3Atomic *dbl;
    int ret = -1;

    if (value == NULL)
        return(-1);
    atomic = sequenceAtomic(seq, index);
    if (atomic == NULL)
        return(-1);
    if (xp3TypeIsNumeric(atomic->type) &&
        (xp3CastAtomic(atomic, XP3_TYPE_DOUBLE, &dbl) == XP3_ERR_OK)) {
        *value = dbl->u.d;
        xp3AtomicUnref(dbl);
        ret = 0;
    }
    xp3AtomicUnref(atomic);
    return(ret);
}

/**
 * Get an item of type xs:boolean. This is not the effective boolean
 * value, which xp3EvaluateBoolean() computes.
 *
 * @param seq    the sequence
 * @param index  the 0-based position of the item
 * @returns 1 for true, 0 for false, or -1 if the item is not an
 *          xs:boolean or there is no such item
 */
int
xp3SequenceBoolean(const xp3Sequence *seq, size_t index) {
    xp3Atomic *atomic;
    int ret;

    if (xp3SequenceAtomicType(seq, index) != XP3_TYPE_BOOLEAN)
        return(-1);
    atomic = sequenceAtomic(seq, index);
    if (atomic == NULL)
        return(-1);
    ret = (atomic->u.boolean != 0);
    xp3AtomicUnref(atomic);
    return(ret);
}

/*
 * Function items
 */

/* Get a function item of a sequence, a map or an array included, which
 * are function items too (XDM 3.1, 2.8.2 and 2.8.3), borrowed from the
 * sequence. Returns 1, or 0 if there is no such item or it is not a
 * function item. */
static int
sequenceFunction(const xp3Sequence *seq, size_t index, xp3Item *item) {
    if ((index >= xp3ValueCount(seq)) || (seq->shape == XP3_SEQ_RANGE) ||
        (xp3ValueItemAt(seq, index, item) <= 0))
        return(0);
    /* The sequence holds the item */
    xp3ItemUnref(*item);
    return((item->kind == XP3_ITEM_FUNCTION) ||
           (item->kind == XP3_ITEM_MAP) || (item->kind == XP3_ITEM_ARRAY));
}

/**
 * Get the arity of a function item: the number of arguments it takes,
 * 1 for a map or an array.
 *
 * @param seq    the sequence
 * @param index  the 0-based position of the item
 * @returns the arity, or -1 if seq is NULL, there is no such item, or
 *          it is not a function item
 */
int
xp3SequenceFunctionArity(const xp3Sequence *seq, size_t index) {
    xp3Item item;

    if (!sequenceFunction(seq, index, &item))
        return(-1);
    if (item.kind != XP3_ITEM_FUNCTION)
        return(1);
    return(item.u.function->arity);
}

/**
 * Get the name of a function item, as fn:function-name returns it (F&O
 * 3.1, 16.1.2). Inline functions, partial applications, maps and arrays
 * have no name (XPath 3.1, 3.1.7 and 3.1.5.1; F&O 3.1, 17.2; an array
 * is no named function either, D91); a coerced function has the name
 * of the function it wraps (3.1.5.3).
 *
 * The strings belong to the item and stay valid as long as the
 * sequence does.
 *
 * @param seq        the sequence
 * @param index      the 0-based position of the item
 * @param uri        set to the namespace URI of the name, or NULL for
 *                   none; may be NULL
 * @param localName  set to the local part of the name, or NULL for a
 *                   function without a name; may be NULL
 * @returns 1 for a function with a name, 0 for one without, or -1 if
 *          seq is NULL, there is no such item, or it is not a function
 *          item; both strings are then NULL
 */
int
xp3SequenceFunctionName(const xp3Sequence *seq, size_t index,
                        const xmlChar **uri, const xmlChar **localName) {
    xp3Item item;

    if (uri != NULL)
        *uri = NULL;
    if (localName != NULL)
        *localName = NULL;
    if (!sequenceFunction(seq, index, &item))
        return(-1);
    if (item.kind != XP3_ITEM_FUNCTION)
        return(0);
    return(xp3FuncItemName(item.u.function, uri, localName, NULL));
}

/**
 * Call a function item that an evaluation returned, from C, as a
 * dynamic function call would (XPath 3.1, 3.1.5.1). The arguments are
 * converted to the function's parameter types by the function
 * conversion rules (3.1.5.2), and the result to its result type. A map
 * or an array is a function item of one argument, which gives the
 * value of a key, as map:get does, or the member at a position, as
 * array:get does (3.11.1.2, 3.11.2.2).
 *
 * What the item captured where it was made stays with it, even after
 * the evaluation that made it has ended and its expression has been
 * freed: the values of the variables an inline function uses, the
 * fixed arguments of a partial application, and for a
 * context-dependent function the focus, the current dateTime and the
 * implicit timezone. Everything the application provides comes from
 * ctx instead: the document resolver, the trace function, the user
 * data and the limits, the depth of xp3SetMaxDepth() included. The
 * context item, the variables and the current dateTime of ctx are not
 * used.
 *
 * The call reads and counts references to the values the item holds,
 * as an evaluation counts those of its variables, so the sequence is
 * used by one thread at a time, as every sequence is; ctx too.
 * Sequences that share function items stay on one thread together:
 * a result of calling an item, or of an evaluation with a variable
 * bound to a sequence of items, may hold the same items as that
 * sequence.
 *
 * This starts a new evaluation, with the limits of ctx counted from
 * zero. The implementation of an extension function calls the items
 * it is given with xp3FunctionCallItem() instead, so that the calls
 * count against the limits of the evaluation that called it, its
 * depth limit included: through this function, recursion from an
 * extension function into an item that calls it again is bounded by
 * nothing but the stack.
 *
 * @param seq    the sequence
 * @param index  the 0-based position of the function item
 * @param ctx    the dynamic context of the call, or NULL for none
 * @param args   the arguments, count sequences; NULL if count is 0
 * @param count  the number of arguments
 * @param error  where to store the error, or NULL, as for
 *               xp3Evaluate(): XPTY0004 if the item is not a function
 *               item or count is not its arity, any error of the
 *               conversion or of the call, XPDY0130 past a limit of
 *               ctx, or NO_MEMORY
 * @returns the result, to be freed with xp3FreeSequence(), or NULL on
 *          error
 */
xp3Sequence *
xp3CallFunction(const xp3Sequence *seq, size_t index,
                xp3DynamicContext *ctx, xp3Sequence **args, size_t count,
                xp3Error **error) {
    xp3Value *fixed[XP3_CALL_ARGS];
    xp3Value **values = NULL;
    xp3FuncItem *func = NULL;
    xp3Value *result = NULL;
    xp3Eval ev;
    xp3Item item;
    size_t i;

    if (error != NULL)
        *error = NULL;
    memset(&ev, 0, sizeof(ev));
    if (!sequenceFunction(seq, index, &item)) {
        evalError(&ev, XP3_ERR_XPTY0004, NULL, "the item to call is not "
                  "a function item");
        goto done;
    }
    func = itemFunction(&ev, item);
    if (func == NULL)
        goto done;
    if (count != (size_t) func->arity) {
        evalError(&ev, XP3_ERR_XPTY0004, NULL, "a function of arity %d is "
                  "called with %lu argument%s", func->arity,
                  (unsigned long) count, (count == 1) ? "" : "s");
        goto done;
    }
    if ((count > 0) && (args == NULL)) {
        evalError(&ev, XP3_ERR_XPTY0004, NULL, "the arguments are NULL");
        goto done;
    }
    for (i = 0; i < count; i++) {
        if (args[i] == NULL) {
            evalError(&ev, XP3_ERR_XPTY0004, NULL, "argument %lu is NULL",
                      (unsigned long) i + 1);
            goto done;
        }
    }
    if (evalSetupContexts(&ev, func->expr, ctx) < 0)
        goto done;
    values = valueArray(&ev, func->arity, fixed);
    if (values == NULL)
        goto done;
    /* An argument may be one that an extension function was given,
     * with constants of another expression (evalDetach()) */
    for (i = 0; i < count; i++) {
        values[i] = evalDetach(&ev, NULL, xp3ValueRef(args[i]));
        if (values[i] == NULL) {
            releaseArgs(values, (int) i);
            goto done;
        }
    }
    result = callItem(&ev, func, values, NULL);

done:
    if (values != fixed)
        xmlFree(values);
    xp3FuncItemUnref(func);
    evalCleanup(&ev);

    /* The result outlives the expression, its constants included */
    if (result != NULL) {
        result = xp3ValueDetach(result);
        if (result == NULL)
            evalNoMemory(&ev);
    }
    if ((result == NULL) && (ev.err == NULL))
        evalNoMemory(&ev);
    if (result != NULL) {
        xp3ErrorFree(ev.err);
    } else if (error != NULL) {
        *error = ev.err;
    } else {
        xp3ErrorFree(ev.err);
    }
    return(result);
}

/**
 * Call a function item from the implementation of an extension
 * function, as a dynamic function call in the expression would (XPath
 * 3.1, 3.1.5.1): the arguments are converted to the function's
 * parameter types by the function conversion rules (3.1.5.2), and the
 * result to its result type. A map or an array is a function item of
 * one argument, as for xp3CallFunction().
 *
 * The call runs within the evaluation that called the extension
 * function, unlike xp3CallFunction(), which starts a new one. Its
 * steps and levels of nesting count against the limits of that
 * evaluation, so recursion through the extension function stops with
 * XPDY0130 at the evaluation's depth limit instead of overflowing the
 * stack, and its trace function, document resolver and user data are
 * those of the evaluation. What the item captured stays with it, as
 * for xp3CallFunction(). An error is recorded on the call, as by
 * xp3FunctionError(): the implementation then returns NULL, and only
 * the first error counts. After an error, further calls return NULL
 * at once.
 *
 * Call it only during the call, from the thread that made it. The
 * arguments may be those the implementation was given, or sequences
 * made with the xp3New*Sequence() functions; they are borrowed. The
 * result may share values with the expression, as the arguments do:
 * return it, or keep it beyond the call with xp3SequenceRef().
 *
 * @param call   the call of the extension function
 * @param seq    the sequence that holds the function item, such as an
 *               argument
 * @param index  the 0-based position of the function item
 * @param args   the arguments, count sequences; NULL if count is 0
 * @param count  the number of arguments
 * @returns the result, to be freed with xp3FreeSequence(), or NULL
 *          after recording the error: XPTY0004 if the item is not a
 *          function item or count is not its arity, any error of the
 *          conversion or of the call, XPDY0130 past a limit of the
 *          evaluation, or NO_MEMORY
 */
xp3Sequence *
xp3FunctionCallItem(xp3FunctionCall *call, const xp3Sequence *seq,
                    size_t index, xp3Sequence **args, size_t count) {
    xp3Value *fixed[XP3_CALL_ARGS];
    xp3Value **values;
    xp3FuncCall *base;
    xp3FuncItem *func;
    xp3Value *result;
    xp3Eval *ev;
    xp3Item item;
    size_t i;
    int arity;

    if (call == NULL)
        return(NULL);
    base = &call->base;
    ev = base->ev;
    if (ev->err != NULL)
        return(NULL);
    arity = xp3SequenceFunctionArity(seq, index);
    if (arity < 0) {
        evalError(ev, XP3_ERR_XPTY0004, base->node, "the item to call is "
                  "not a function item");
        return(NULL);
    }
    if (count != (size_t) arity) {
        evalError(ev, XP3_ERR_XPTY0004, base->node, "a function of arity "
                  "%d is called with %lu arguments", arity,
                  (unsigned long) count);
        return(NULL);
    }
    if ((count > 0) && (args == NULL)) {
        evalError(ev, XP3_ERR_XPTY0004, base->node, "the arguments are "
                  "NULL");
        return(NULL);
    }
    for (i = 0; i < count; i++) {
        if (args[i] == NULL) {
            evalError(ev, XP3_ERR_XPTY0004, base->node, "argument %lu is "
                      "NULL", (unsigned long) i + 1);
            return(NULL);
        }
    }
    /* A map or an array gets a function item of its own */
    (void) sequenceFunction(seq, index, &item);
    func = itemFunction(ev, item);
    if (func == NULL)
        return(NULL);
    values = valueArray(ev, arity, fixed);
    if (values == NULL) {
        xp3FuncItemUnref(func);
        return(NULL);
    }
    /* The arguments hold constants of the expression evaluated, if
     * any; callInContext() copies them for an item of another one */
    for (i = 0; i < count; i++)
        values[i] = xp3ValueRef(args[i]);
    /* The extra level is for the frames of the static call, of
     * callExtension() and of the implementation, which are part of
     * each level of a recursion through the extension. It is counted
     * here, not for every call of an extension function, so that one
     * at the deepest node of a tree that compiles doesn't reach the
     * limit (D75). */
    result = callItemFrom(base, func, values, func->arity, 1);
    if (values != fixed)
        xmlFree(values);
    xp3FuncItemUnref(func);
    return(result);
}
