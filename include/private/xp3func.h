/**
 * @file
 *
 * @brief Built-in function table (internal)
 *
 * @copyright Copyright (C) 2026 Antonio Nešić (nesic.antonio@gmail.com).
 * See COPYING for the status of this software.
 *
 * @author Antonio Nešić (nesic.antonio@gmail.com)
 */

#ifndef XP3_XP3FUNC_H
#define XP3_XP3FUNC_H

#include <stddef.h>
#include <stdint.h>

#include <libxml/uri.h>
#include <libxml/xmlstring.h>

#include <libxpath3/xpath3.h>
#include "private/xp3ast.h"
#include "private/xp3context.h"
#include "private/xp3array.h"
#include "private/xp3error.h"
#include "private/xp3map.h"
#include "private/xp3tree.h"
#include "private/xp3value.h"

/* Namespace of a built-in function */
typedef enum {
    XP3_FUNC_NS_FN = 0,         /* http://www.w3.org/2005/xpath-functions */
    XP3_FUNC_NS_MATH,           /* .../xpath-functions/math */
    XP3_FUNC_NS_MAP,            /* .../xpath-functions/map */
    XP3_FUNC_NS_ARRAY           /* .../xpath-functions/array */
} xp3FuncNamespace;

/*
 * Flags of a signature. Apart from XP3_FUNC_VARIADIC,
 * XP3_FUNC_EXTENSION and XP3_FUNC_HIDDEN, they are the function
 * properties of F&O 3.1, 1.7.4. Constant folding needs them:
 * a call can only be folded if none of the first four are set.
 * XP3_FUNC_ORDER does not prevent folding, because any one order is a
 * valid result; it tells the evaluator that the order of the result
 * cannot be relied on between calls.
 */
#define XP3_FUNC_VARIADIC (1 << 0)  /* fn:concat: also any higher arity */
#define XP3_FUNC_FOCUS (1 << 1)     /* focus-dependent */
#define XP3_FUNC_CONTEXT (1 << 2)   /* context-dependent */
#define XP3_FUNC_NONDETERMINISTIC (1 << 3)
#define XP3_FUNC_HIGHER_ORDER (1 << 4) /* takes or returns a function */
#define XP3_FUNC_ORDER (1 << 5)     /* nondeterministic with respect to
                                     * ordering: fn:distinct-values,
                                     * fn:unordered, map:keys... */
#define XP3_FUNC_EXTENSION (1 << 6) /* registered with
                                     * xp3RegisterFunction(): the info
                                     * of an xp3ExtFunction */
#define XP3_FUNC_HIDDEN (1 << 7)    /* not in the table, so no name or
                                     * fn:function-lookup reaches it:
                                     * see xp3FuncHidden() */

/*
 * The type of a parameter or result, as a SequenceType of the parse
 * tree (xp3ast.h) would give it:
 *
 *   ATOMIC_TYPE     type: an xp3TypeId, or XP3_SCHEMA_NUMERIC
 *   KIND_TEST       type: an xp3KindTestKind; element(N) and
 *                   document-node(E) keep only their kind
 *   ANY_ITEM_TYPE   item()
 *   FUNCTION_TEST,  function(*), map(*) and array(*); typed tests
 *   MAP_TEST,       keep only their kind, except for the results that
 *   ARRAY_TEST      xp3FuncResultTest() gives in full
 *   NONE            "none", the result of fn:error, which never
 *                   returns
 */
typedef struct {
    xp3AstKind kind;
    int type;
    xp3Occurrence occurrence;
} xp3FuncType;

/* One signature of a built-in function, with a fixed arity */
typedef struct _xp3FuncInfo xp3FuncInfo;

struct _xp3FuncInfo {
    xp3FuncNamespace ns;
    const char *name;           /* local name, for example "substring" */
    int arity;                  /* the minimum if XP3_FUNC_VARIADIC */
    xp3LanguageLevel level;     /* the first level that has it */
    int flags;
    const char *signature;      /* as written in F&O 3.1 */
    xp3FuncType result;
    const xp3FuncType *params;  /* arity of them, NULL for none; further
                                 * arguments of a variadic function have
                                 * the type of the last */
};

/*
 * An extension function, made from its signature by
 * xp3CompileSignature(). The info has XP3_FUNC_EXTENSION and level
 * XP3_XPATH_20, as the function exists at every level; its ns is
 * unused, the namespace is uri. The parameter types and the strings
 * are in the same allocation as the entry, so xmlFree() frees it all.
 */
typedef struct _xp3ExtFunction xp3ExtFunction;

struct _xp3ExtFunction {
    xp3FuncInfo info;           /* first, so that the info of an
                                 * extension function can be cast to
                                 * its entry (evalCall()) */
    const xmlChar *uri;
    xp3FunctionImpl impl;
    void *userData;
    xp3ExtFunction *next;       /* in the static context, the next
                                 * arity of the same name, or NULL; NULL
                                 * in the copy an expression holds */
};

const xp3FuncInfo *
xp3FuncLookup(const xmlChar *uri, const xmlChar *localName, int arity,
              xp3LanguageLevel level);

int
xp3FuncNameExists(const xmlChar *uri, const xmlChar *localName,
                  xp3LanguageLevel level);

const xmlChar *
xp3FuncNamespaceUri(xp3FuncNamespace ns);

size_t
xp3FuncCount(void);

int
xp3FuncNeverFolded(const xp3FuncInfo *info);

int
xp3FuncNeedsNamespaces(const xp3FuncInfo *info);

int
xp3FuncNeedsDecimalFormats(const xp3FuncInfo *info);

int
xp3FuncNeedsExtensions(const xp3FuncInfo *info);

const xp3FuncInfo *
xp3FuncAt(size_t index);

const xp3AstNode *
xp3FuncResultTest(const xp3FuncInfo *info);

/*
 * Built-in functions that are no functions of F&O, which the library
 * makes function items of itself: the next and permute functions of
 * the map fn:random-number-generator returns (D106). They take the
 * state of the generator as their first argument, which the item fixes
 * by partial application (xp3FuncBoundItem()), so the items are
 * anonymous and have the arity and signature 4.9.1 gives them.
 */
typedef enum {
    XP3_HIDDEN_RANDOM_NEXT = 0,
    XP3_HIDDEN_RANDOM_PERMUTE
} xp3HiddenFunc;

const xp3FuncInfo *
xp3FuncHidden(xp3HiddenFunc id);

/*
 * Implementations
 *
 * A function call is evaluated eagerly (doc/DESIGN.md 7.1): the
 * evaluator evaluates the arguments, applies the function conversion
 * rules of XPath 3.1, 3.1.5.2 to each, and passes them to the
 * implementation, which so gets values of the declared types: for an
 * xs:double? parameter, the empty sequence or one xs:double. The
 * arguments are borrowed; the implementation returns a new value with
 * one reference, or NULL after recording an error.
 *
 * Everything else an implementation needs from the evaluation goes
 * through the call, which stays opaque: the focus, errors with their
 * position, the step counter, the limits on sequences and the document
 * order of the evaluation. Results with
 * more than one item are built with xp3FuncBuilderInit() and its
 * companions, so that limits and allocation failures behave as for
 * every other expression. Work on strings counts a step per
 * XP3_BYTES_PER_STEP bytes read or made (xp3FuncBytes()), and a
 * string is checked against the byte limit of a fold before it is
 * built (xp3FuncStringFits()).
 */
typedef struct _xp3FuncCall xp3FuncCall;

/* Reading or making this many bytes of strings, or measuring values
 * while folding, costs a step, so that the step limit bounds the time
 * spent on long strings while short ones cost next to nothing */
#define XP3_BYTES_PER_STEP 256

typedef xp3Value *(*xp3FuncImpl)(xp3FuncCall *call, xp3Value **args,
                                 int count);

xp3FuncImpl
xp3FuncImplementation(const xp3FuncInfo *info);

/* The call interface, in xp3eval.c */
int
xp3FuncFocus(xp3FuncCall *call, xp3Item *item, uint64_t *position,
             uint64_t *size);

void
xp3FuncError(xp3FuncCall *call, xp3ErrCode code, const char *format, ...);

void
xp3FuncUserError(xp3FuncCall *call, const xmlChar *uri,
                 const xmlChar *localName, const xmlChar *description);

int
xp3FuncSteps(xp3FuncCall *call, uint64_t steps);

int
xp3FuncBytes(xp3FuncCall *call, uint64_t bytes);

int
xp3FuncStringFits(xp3FuncCall *call, size_t len);

xp3LanguageLevel
xp3FuncLevel(xp3FuncCall *call);

xp3Clock *
xp3FuncClock(xp3FuncCall *call);

const xmlChar *
xp3FuncBaseUri(xp3FuncCall *call);

const xmlChar *
xp3FuncStaticNamespace(xp3FuncCall *call, const xmlChar *prefix);

const xp3DecimalFormat *
xp3FuncDecimalFormat(xp3FuncCall *call, const xmlChar *uri,
                     const xmlChar *name);

void
xp3FuncTrace(xp3FuncCall *call, const xp3Value *value, const xmlChar *label);

void
xp3FuncBuilderInit(xp3FuncCall *call, xp3SeqBuilder *builder);

int
xp3FuncBuilderAdd(xp3FuncCall *call, xp3SeqBuilder *builder, xp3Item item);

int
xp3FuncSortNodes(xp3FuncCall *call, xp3SeqBuilder *builder);

int
xp3FuncNodePosition(xp3FuncCall *call, xmlNodePtr node, size_t *position);

xp3Value *
xp3FuncBuilderFinish(xp3FuncCall *call, xp3SeqBuilder *builder);

void
xp3FuncMapBuilderInit(xp3FuncCall *call, xp3MapBuilder *builder);

void
xp3FuncMapError(xp3FuncCall *call, xp3ErrCode code);

int
xp3FuncMapWork(xp3FuncCall *call, xp3MapWork *work);

void
xp3FuncArrayBuilderInit(xp3FuncCall *call, xp3ArrayBuilder *builder);

int
xp3FuncArrayAdd(xp3FuncCall *call, xp3ArrayBuilder *builder,
                xp3Value *member);

int
xp3FuncArrayAddMember(xp3FuncCall *call, xp3ArrayBuilder *builder,
                      const xp3Array *array, size_t index);

xp3Value *
xp3FuncArrayFinish(xp3FuncCall *call, xp3ArrayBuilder *builder);

int
xp3FuncEnter(xp3FuncCall *call);

void
xp3FuncLeave(xp3FuncCall *call);

xp3Value *
xp3FuncAtomic(xp3FuncCall *call, xp3Atomic *atomic);

xp3Value *
xp3FuncAtomize(xp3FuncCall *call, xp3Value *value);

const xmlChar *
xp3FuncString(const xp3Value *value);

const xp3FuncInfo *
xp3FuncFindExtension(xp3FuncCall *call, const xmlChar *uri,
                     const xmlChar *localName, int arity);

xp3Value *
xp3FuncNamedItem(xp3FuncCall *call, const xp3FuncInfo *info, int arity,
                 int type, xp3Atomic *qname);

/*
 * Calling function items from the higher-order functions (D80): the
 * item of a function argument with its arity checked, a call as a
 * dynamic call makes it, and the conversion of its value to the result
 * type of the test the parameter has in F&O, which the table keeps as
 * function(*).
 */
xp3FuncItem *
xp3FuncFunctionArg(xp3FuncCall *call, const xp3Value *value, int index,
                   int arity, const char *expected);

xp3Value *
xp3FuncCallItem(xp3FuncCall *call, xp3FuncItem *func, xp3Value **args,
                int count);

xp3Value *
xp3FuncConvertResult(xp3FuncCall *call, const xp3FuncItem *func,
                     xp3Value *value, const xp3FuncType *type);

xp3FuncItem *
xp3FuncBoundItem(xp3FuncCall *call, const xp3FuncInfo *info,
                 xp3Value *first);

/*
 * The seed fn:random-number-generator uses without one (F&O 3.1,
 * 4.9.1): drawn by xp3fnrandom.c when an evaluation first needs it, and
 * kept by the evaluation until it ends, so that every call in it gives
 * the same generator (D106).
 */
typedef struct {
    int drawn;
    uint64_t value;
} xp3RandomSeed;

xp3RandomSeed *
xp3FuncRandomSeed(xp3FuncCall *call);

/*
 * The trees that fn:analyze-string, fn:json-to-xml, fn:parse-xml and
 * fn:parse-xml-fragment build (xp3tree.h), which the evaluation holds
 * until it ends (doc/DESIGN.md 4.6).
 */
xp3Tree *
xp3FuncNewTree(xp3FuncCall *call, xmlDocPtr doc);

/*
 * The compiled regular expressions of an evaluation, in xp3fnregex.c.
 * The evaluation creates the cache when a call first asks for it
 * (xp3FuncRegexCache()) and frees it at its end, as it does its
 * document order, so compiled expressions stay immutable.
 */
typedef struct _xp3RegexCache xp3RegexCache;

xp3RegexCache *
xp3RegexCacheNew(void);

void
xp3RegexCacheFree(xp3RegexCache *cache);

xp3RegexCache *
xp3FuncRegexCache(xp3FuncCall *call);

/*
 * The documents of an evaluation, in xp3fndoc.c: each absolute URI
 * fn:doc or fn:doc-available asked the resolver of the dynamic context
 * for, with its answer, so that the resolver is called once per URI
 * and the same URI gives the same document (F&O 3.1, 14.6.1). The
 * evaluation creates the table when a call first needs it, if there is
 * a resolver, and frees it at its end; the documents belong to the
 * application.
 */
typedef struct _xp3DocCache xp3DocCache;

/* The most URIs one evaluation may ask the resolver for, answered or
 * not, past which fn:doc and fn:doc-available raise LIMIT */
#define XP3_MAX_DOC_URIS 1000

/* The steps a call of the resolver costs, besides the bytes of its URI:
 * it may read and parse a file */
#define XP3_DOC_RESOLVER_STEPS 1000

xp3DocCache *
xp3DocCacheNew(xp3DocumentResolver resolver, void *userData);

void
xp3DocCacheFree(xp3DocCache *cache);

int
xp3FuncDocCache(xp3FuncCall *call, xp3DocCache **cache);

/*
 * The text resources of an evaluation, in xp3fndoc.c: each absolute URI
 * fn:json-doc or an unparsed-text function asked the text resolver of
 * the dynamic context for, with its bytes, or that there are none, and
 * the texts decoded from them, so that the resolver is called once per
 * URI and the same URI and encoding give the same text (F&O 3.1, 1.7.4
 * and 14.6.7). The evaluation creates the table when a call first needs
 * it, if there is a text resolver, and frees it at its end, with the
 * bytes and the texts.
 */
typedef struct _xp3TextCache xp3TextCache;

/* The most URIs one evaluation may ask the text resolver for, past
 * which these functions raise XPDY0130, and the steps a call of it costs
 * besides the bytes of its URI and of its answer: as for documents */
#define XP3_MAX_TEXT_URIS XP3_MAX_DOC_URIS
#define XP3_TEXT_RESOLVER_STEPS XP3_DOC_RESOLVER_STEPS

xp3TextCache *
xp3TextCacheNew(xp3TextResolver resolver, void *userData);

void
xp3TextCacheFree(xp3TextCache *cache);

int
xp3FuncTextCache(xp3FuncCall *call, xp3TextCache **cache);

int
xp3FuncTextResource(xp3FuncCall *call, const xmlChar *arg,
                    const xmlChar **text, size_t *len);

/*
 * The environment variables of a dynamic context (XPath 3.1, 2.1.2), in
 * xp3fnenv.c: the list xp3SetEnvironment() copied, which never changes
 * afterwards. Each evaluation holds a reference to the list of its
 * dynamic context from its start to its end, so it sees the list as it
 * was when it started, whatever the application sets meanwhile (F&O
 * 3.1, 14.6.8; D105). The count isn't atomic: a list belongs to one
 * dynamic context, which one thread uses at a time.
 */
typedef struct _xp3Environment xp3Environment;

int
xp3EnvironmentNew(const char *const *env, xp3Environment **list);

xp3Environment *
xp3EnvironmentRef(xp3Environment *list);

void
xp3EnvironmentUnref(xp3Environment *list);

const xp3Environment *
xp3FuncEnvironment(xp3FuncCall *call);

/*
 * A string being built as the result of a function, in one buffer
 * that doubles as it grows, in xp3fnstring.c. Appending counts the
 * bytes as made and checks them against the byte limit of a fold.
 */
typedef struct {
    xmlChar *data;
    size_t len;
    size_t cap;
    size_t counted;             /* bytes counted as steps so far */
    const char *name;           /* the function, for messages */
} xp3StrBuf;

void
xp3StrBufInit(xp3StrBuf *buf, const char *name);

int
xp3StrBufAppend(xp3FuncCall *call, xp3StrBuf *buf, const xmlChar *str,
                size_t len);

xp3Value *
xp3StrBufFinish(xp3FuncCall *call, xp3StrBuf *buf);

/*
 * Collations (F&O 3.1, 5.3), in xp3fnstring.c. The Unicode codepoint
 * collation is the default. The URIs of the UCA family (5.3.3) are
 * accepted with fallback to it, and the HTML ASCII case-insensitive
 * collation (5.3.4) is supported; any other URI raises FOCH0002.
 */
#define XP3_COLLATION_URI_CODEPOINT \
    "http://www.w3.org/2005/xpath-functions/collation/codepoint"
#define XP3_COLLATION_URI_HTML_ASCII \
    "http://www.w3.org/2005/xpath-functions/collation/" \
    "html-ascii-case-insensitive"
#define XP3_COLLATION_URI_UCA "http://www.w3.org/2013/collation/UCA"

/* How a collation compares strings */
typedef enum {
    XP3_COLLATION_CODEPOINT = 0, /* codepoint order, also for UCA URIs */
    XP3_COLLATION_HTML_ASCII    /* A to Z as a to z, then codepoint
                                 * order */
} xp3Collation;

int
xp3FuncCollation(xp3FuncCall *call, const xp3Value *uri,
                 xp3Collation *collation);

int
xp3CollationCompare(xp3Collation collation, const xmlChar *str1,
                    const xmlChar *str2);

/* Implementations in xp3fnseq.c */
xp3Value *
xp3FnTrue(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnFalse(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnNot(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnBoolean(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnString(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnData(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnNumber(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnError(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnTrace(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnPosition(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnLast(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnEmpty(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnExists(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnHead(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnTail(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnInsertBefore(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnRemove(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnReverse(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnUnordered(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnSubsequence(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnZeroOrOne(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnOneOrMore(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnExactlyOne(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnCount(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnDistinctValues(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnIndexOf(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnDeepEqual(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnSum(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnAvg(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnMin(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnMax(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnSort(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnArraySort(xp3FuncCall *call, xp3Value **args, int count);

/* Implementations in xp3fnhof.c */
xp3Value *
xp3FnFunctionLookup(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnFunctionName(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnFunctionArity(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnForEach(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnFilter(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnFoldLeft(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnFoldRight(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnForEachPair(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnApply(xp3FuncCall *call, xp3Value **args, int count);

/* Implementations in xp3fnmap.c */
xp3Value *
xp3FnMapMerge(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnMapSize(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnMapKeys(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnMapContains(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnMapGet(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnMapFind(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnMapPut(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnMapEntry(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnMapRemove(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnMapForEach(xp3FuncCall *call, xp3Value **args, int count);

/* Implementations in xp3fnarray.c */
xp3Value *
xp3FnArraySize(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnArrayGet(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnArrayPut(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnArrayAppend(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnArraySubarray(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnArrayRemove(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnArrayInsertBefore(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnArrayHead(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnArrayTail(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnArrayReverse(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnArrayJoin(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnArrayForEach(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnArrayFilter(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnArrayFoldLeft(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnArrayFoldRight(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnArrayForEachPair(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnArrayFlatten(xp3FuncCall *call, xp3Value **args, int count);

/* Implementations in xp3fnstring.c */
xp3Value *
xp3FnDefaultCollation(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnCodepointsToString(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnStringToCodepoints(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnCompare(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnCodepointEqual(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnContainsToken(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnConcat(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnStringJoin(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnSubstring(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnStringLength(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnNormalizeSpace(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnNormalizeUnicode(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnUpperCase(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnLowerCase(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnTranslate(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnContains(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnStartsWith(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnEndsWith(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnSubstringBefore(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnSubstringAfter(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnTokenize(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnEncodeForUri(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnIriToUri(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnEscapeHtmlUri(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnResolveUri(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnStaticBaseUri(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnCollationKey(xp3FuncCall *call, xp3Value **args, int count);

/* Parsing a URI reference and resolving it with libxml2, in
 * xp3fnstring.c */
int
xp3UriParse(const xmlChar *str, xmlURIPtr *uri);

int
xp3UriBuild(const xmlChar *relative, const xmlChar *base,
            xmlChar **resolved);

int
xp3UriIsHierarchical(const xmlChar *uri, const char *scheme);

/* Implementations in xp3fndoc.c */
xp3Value *
xp3FnDoc(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnDocAvailable(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnCollection(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnUnparsedText(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnUnparsedTextLines(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnUnparsedTextAvailable(xp3FuncCall *call, xp3Value **args, int count);

/* Implementations in xp3fnenv.c */
xp3Value *
xp3FnEnvironmentVariable(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnAvailableEnvironmentVariables(xp3FuncCall *call, xp3Value **args,
                                   int count);

/* Implementations in xp3fnrandom.c */
xp3Value *
xp3FnRandomNumberGenerator(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnRandomNext(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnRandomPermute(xp3FuncCall *call, xp3Value **args, int count);

/* Implementations in xp3fnparse.c */
xp3Value *
xp3FnParseXml(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnParseXmlFragment(xp3FuncCall *call, xp3Value **args, int count);

/* Implementations in xp3fnjson.c */
xp3Value *
xp3FnParseJson(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnJsonDoc(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnJsonToXml(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnXmlToJson(xp3FuncCall *call, xp3Value **args, int count);

/* Implementations in xp3fnregex.c */
xp3Value *
xp3FnMatches(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnReplace(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnTokenizeRegex(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnAnalyzeString(xp3FuncCall *call, xp3Value **args, int count);

/* Implementations in xp3fnnode.c */
xp3Value *
xp3FnNodeName(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnName(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnLocalName(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnNamespaceUri(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnRoot(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnPath(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnHasChildren(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnInnermost(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnOutermost(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnInScopePrefixes(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnNamespaceUriForPrefix(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnLang(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnBaseUri(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnDocumentUri(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnGenerateId(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnNilled(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnId(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnIdref(xp3FuncCall *call, xp3Value **args, int count);

/* The in-scope namespaces of an element, in xp3fnnode.c */
int
xp3FuncInScopeNamespace(xp3FuncCall *call, xmlNodePtr element,
                        const xmlChar *prefix, const xmlChar **uri);

/* Implementations in xp3fnnumeric.c */
xp3Value *
xp3FnAbs(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnCeiling(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnFloor(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnRound(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnRoundHalfToEven(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3MathPi(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3MathExp(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3MathExp10(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3MathLog(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3MathLog10(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3MathPow(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3MathSqrt(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3MathSin(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3MathCos(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3MathTan(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3MathAsin(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3MathAcos(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3MathAtan(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3MathAtan2(xp3FuncCall *call, xp3Value **args, int count);

/* Implementations in xp3fndatetime.c */
xp3Value *
xp3FnYearsFromDuration(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnMonthsFromDuration(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnDaysFromDuration(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnHoursFromDuration(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnMinutesFromDuration(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnSecondsFromDuration(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnYearFrom(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnMonthFrom(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnDayFrom(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnHoursFrom(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnMinutesFrom(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnSecondsFrom(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnTimezoneFrom(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnDateTime(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnAdjustDateTimeToTimezone(xp3FuncCall *call, xp3Value **args,
                              int count);

xp3Value *
xp3FnAdjustDateToTimezone(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnAdjustTimeToTimezone(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnCurrentDateTime(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnCurrentDate(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnCurrentTime(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnImplicitTimezone(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnParseIetfDate(xp3FuncCall *call, xp3Value **args, int count);

/* Implementations in xp3fnformat.c */
xp3Value *
xp3FnFormatInteger(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnFormatNumber(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnFormatDateTime(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnFormatDate(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnFormatTime(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnDefaultLanguage(xp3FuncCall *call, xp3Value **args, int count);

/* Implementations in xp3fnqname.c */
xp3Value *
xp3FnQName(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnResolveQName(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnPrefixFromQName(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnLocalNameFromQName(xp3FuncCall *call, xp3Value **args, int count);

xp3Value *
xp3FnNamespaceUriFromQName(xp3FuncCall *call, xp3Value **args, int count);

#endif /* XP3_XP3FUNC_H */
