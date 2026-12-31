/**
 * @file
 *
 * @brief Dynamic context and evaluation (internal)
 *
 * @copyright Copyright (C) 2026 Antonio Nešić (nesic.antonio@gmail.com).
 * See COPYING for the status of this software.
 *
 * @author Antonio Nešić (nesic.antonio@gmail.com)
 */

#ifndef XP3_XP3EVAL_H
#define XP3_XP3EVAL_H

#include <stddef.h>
#include <stdint.h>

#include <libxml/tree.h>
#include <libxml/xmlstring.h>

#include <libxpath3/xpath3.h>
#include "private/xp3ast.h"
#include "private/xp3context.h"
#include "private/xp3error.h"
#include "private/xp3ops.h"
#include "private/xp3value.h"

/*
 * Default limit on the nesting of evaluation: how many calls of
 * evalNode() may be active at once (xp3SetMaxDepth()). It is the bound
 * on the depth of the tree: evaluation recurses only into the nodes
 * below the one it evaluates, so nothing that compiles reaches it
 * unless it recurses through function items (doc/DESIGN.md 7.3,
 * test/teststack.c).
 */
#define XP3_DEFAULT_MAX_DEPTH XP3_MAX_TREE_DEPTH

/* A variable bound in a dynamic context */
typedef struct {
    xmlChar *uri;               /* NULL for no namespace */
    xmlChar *localName;
    xp3Value *value;            /* one reference */
} xp3BoundVariable;

/*
 * The dynamic context (XPath 3.1, 2.1.2) that evaluations start from.
 * Evaluating only reads it, but the values it holds are reference
 * counted, so one context is used by one thread at a time.
 */
struct _xp3DynamicContext {
    xmlNodePtr contextNode;     /* as set, NULL for none; mapped to
                                 * its XDM node per evaluation */
    xp3BoundVariable *variables;
    int variableCount;
    int variableMax;
    size_t maxSequenceLength;
    uint64_t maxOperations;     /* steps an evaluation may take, 0 for
                                 * no limit (xp3SetMaxSteps()) */
    unsigned int maxDepth;      /* nesting of an evaluation, never 0
                                 * (xp3SetMaxDepth()) */
    void *userData;             /* for extension functions, never freed */
    int hasCurrentDateTime;     /* set by xp3SetCurrentDateTime() */
    xp3DateTime currentDateTime; /* an xs:dateTime with a timezone */
    int hasImplicitTimezone;    /* set by xp3SetImplicitTimezone() */
    int implicitTimezone;       /* minutes east of UTC */
    xp3ClockSource clockSource; /* internal, for tests: read instead of
                                 * the system clock; NULL for it */
    xp3TraceFunc traceFunc;     /* called by fn:trace, or NULL */
    void *traceData;            /* passed to traceFunc */
    xp3DocumentResolver docResolver; /* called by fn:doc and
                                 * fn:doc-available, or NULL */
    void *docResolverData;      /* passed to docResolver */
    xp3TextResolver textResolver; /* called by fn:json-doc and the
                                 * unparsed-text functions, or NULL */
    void *textResolverData;     /* passed to textResolver */
    struct _xp3Environment *environment; /* one reference, NULL for no
                                 * environment variables
                                 * (xp3SetEnvironment()) */
};

xp3ErrCode
xp3EffectiveBoolean(const xp3Value *value, int *result);

xp3ErrCode
xp3EvalConstant(const xp3AstNode *node, xp3Value **slots, int slotCount,
                xp3LanguageLevel level,
                const xp3StaticNamespaces *namespaces,
                const xp3DecimalFormats *decimalFormats,
                uint64_t maxOperations, size_t maxItems, size_t maxBytes,
                xp3Value **value, uint64_t *operations);

#endif /* XP3_XP3EVAL_H */
