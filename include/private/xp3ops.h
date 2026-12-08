/**
 * @file
 *
 * @brief Operations on atomic values: arithmetic, comparison, casting
 * (internal)
 *
 * @copyright Copyright (C) 2026 Antonio Nešić (nesic.antonio@gmail.com).
 * See COPYING for the status of this software.
 *
 * @author Antonio Nešić (nesic.antonio@gmail.com)
 */

#ifndef XP3_XP3OPS_H
#define XP3_XP3OPS_H

#include <libxpath3/xpath3.h>
#include "private/xp3ast.h"
#include "private/xp3error.h"
#include "private/xp3types.h"
#include "private/xp3value.h"

/* A prefix of the statically known namespaces and its URI */
typedef struct {
    const xmlChar *prefix;
    const xmlChar *uri;
} xp3NsBinding;

/*
 * The statically known namespaces and the default element/type
 * namespace (XPath 3.1, 2.1.1), as a compiled expression keeps them to
 * cast strings to xs:QName (F&O 3.1, 18.2), also while it is evaluated.
 * The strings live in the expression's tree.
 */
typedef struct {
    const xp3NsBinding *bindings;
    int count;
    const xmlChar *defaultElementNs;    /* NULL for no namespace */
} xp3StaticNamespaces;

/* A lexical QName split into its parts */
typedef struct {
    xmlChar *text;              /* the string with whitespace collapsed,
                                 * which holds the parts */
    const xmlChar *prefix;      /* NULL for none */
    const xmlChar *local;
} xp3LexicalQName;

int
xp3TypeIsNumeric(xp3TypeId type);

int
xp3TypeIsInteger(xp3TypeId type);

xp3ErrCode
xp3Arithmetic(xp3AstOp op, const xp3Atomic *left, const xp3Atomic *right,
              xp3Clock *clock, xp3Atomic **res);

xp3ErrCode
xp3NegateNumber(const xp3Atomic *value, xp3Atomic **res);

xp3ErrCode
xp3CompareAtomics(xp3AstOp op, const xp3Atomic *left, const xp3Atomic *right,
                  xp3LanguageLevel level, xp3Clock *clock, int *result);

xp3ErrCode
xp3CastAtomic(const xp3Atomic *value, xp3TypeId target, xp3Atomic **res);

int
xp3IsNCName(const xmlChar *str);

xp3ErrCode
xp3ParseLexicalQName(const xmlChar *str, xp3LexicalQName *qname);

void
xp3LexicalQNameClear(xp3LexicalQName *qname);

const xmlChar *
xp3StaticNamespaceUri(const xp3StaticNamespaces *namespaces,
                      const xmlChar *prefix);

xp3ErrCode
xp3CastToQName(const xmlChar *str, const xp3StaticNamespaces *namespaces,
               xp3Atomic **res);

#endif /* XP3_XP3OPS_H */
