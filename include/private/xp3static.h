/**
 * @file
 *
 * @brief Static analysis and compiled expressions (internal)
 *
 * @copyright Copyright (C) 2026 Antonio Nešić (nesic.antonio@gmail.com).
 * See COPYING for the status of this software.
 *
 * @author Antonio Nešić (nesic.antonio@gmail.com)
 */

#ifndef XP3_XP3STATIC_H
#define XP3_XP3STATIC_H

#include <stddef.h>

#include <libxml/xmlstring.h>

#include <libxpath3/xpath3.h>
#include "private/xp3ast.h"
#include "private/xp3atomic.h"
#include "private/xp3context.h"
#include "private/xp3func.h"
#include "private/xp3ops.h"
#include "private/xp3types.h"
#include "private/xp3value.h"

/*
 * The built-in schema types an ATOMIC_TYPE node can name, stored in its
 * op after analysis: an xp3TypeId for the atomic types, then the other
 * types of XML Schema 1.1 and XDM 3.1 that expressions can name.
 */
typedef enum {
    XP3_SCHEMA_NUMERIC = XP3_TYPE_COUNT, /* xs:numeric, a union (3.1) */
    XP3_SCHEMA_ERROR,           /* xs:error, a union without members */
    XP3_SCHEMA_NMTOKENS,        /* list of xs:NMTOKEN */
    XP3_SCHEMA_IDREFS,          /* list of xs:IDREF */
    XP3_SCHEMA_ENTITIES,        /* list of xs:ENTITY */
    XP3_SCHEMA_ANY_SIMPLE,      /* xs:anySimpleType */
    XP3_SCHEMA_ANY,             /* xs:anyType, complex */
    XP3_SCHEMA_UNTYPED          /* xs:untyped, complex */
} xp3SchemaType;

/* A declared variable that a compiled expression uses */
typedef struct {
    const xmlChar *uri;         /* NULL for no namespace */
    const xmlChar *localName;
    int slot;
} xp3ExprVariable;

/*
 * A compiled expression: the tree annotated by static analysis. It
 * holds copies of everything it needs from the static context, so the
 * context can be freed after compiling, and it is never changed after
 * compiling, so several evaluations can share it. Only its count
 * changes: xp3FreeExpr() releases the reference of the caller, and
 * each function item an evaluation makes holds one more
 * (xp3ExprRef()), so the expression lives as long as the last of
 * them.
 */
struct _xp3Expr {
    xp3SharedCount refs;
    xp3Ast *ast;                /* owns all memory below */
    xp3LanguageLevel level;
    int slotCount;              /* variable slots evaluation needs */
    int variableCount;
    xp3ExprVariable *variables; /* declared variables used, in the order
                                 * of their first use */
    int constantCount;
    xp3Value **constants;       /* the values of CONSTANT nodes, see
                                 * xp3ValueMakeConstant() */
    const xp3StaticNamespaces *namespaces; /* for casting strings to
                                 * xs:QName and the calls of
                                 * xp3FuncNeedsNamespaces(), NULL if
                                 * the expression has neither */
    const xmlChar *baseUri;     /* the static base URI, NULL if the
                                 * context had none */
    const xp3DecimalFormats *decimalFormats; /* the declared decimal
                                 * formats, for fn:format-number, NULL
                                 * if it isn't called or the context
                                 * declared none */
    int extensionCount;
    const xp3ExtFunction **extensions; /* copies of all the extension
                                 * functions of the static context, for
                                 * fn:function-lookup, NULL if it isn't
                                 * called */
};

xp3Expr *
xp3CompileLength(const xp3StaticContext *ctx, const xmlChar *expr,
                 size_t length, xp3Error **error);

xp3Expr *
xp3ExprRef(const xp3Expr *expr);

void
xp3ExprUnref(xp3Expr *expr);

int
xp3ConstructorType(const xmlChar *uri, const xmlChar *localName,
                   xp3LanguageLevel level);

xp3ExtFunction *
xp3CompileSignature(const xp3StaticContext *ctx, const xmlChar *signature,
                    xp3Error **error);

#endif /* XP3_XP3STATIC_H */
