/**
 * @file
 *
 * @brief Function items (internal)
 *
 * @copyright Copyright (C) 2026 Antonio Nešić (nesic.antonio@gmail.com).
 * See COPYING for the status of this software.
 *
 * @author Antonio Nešić (nesic.antonio@gmail.com)
 */

#ifndef XP3_XP3FUNCITEM_H
#define XP3_XP3FUNCITEM_H

#include <stdint.h>

#include <libxml/xmlstring.h>

#include "private/xp3ast.h"
#include "private/xp3datetime.h"
#include "private/xp3func.h"
#include "private/xp3value.h"

/* How a function item was made (doc/DESIGN.md 4.1) */
typedef enum {
    XP3_FUNC_ITEM_NAMED = 0,    /* a reference to a built-in, extension
                                 * or constructor function, f#2, or
                                 * what fn:function-lookup found */
    XP3_FUNC_ITEM_INLINE,       /* function($x) { ... } */
    XP3_FUNC_ITEM_PARTIAL,      /* a partial application, f(?, 1) */
    XP3_FUNC_ITEM_COERCED,      /* a function item passed where a typed
                                 * function test is expected (XPath 3.1,
                                 * 3.1.5.3) */
    XP3_FUNC_ITEM_MAP,          /* a map used as a function item, see
                                 * xp3FuncItemFromMap() */
    XP3_FUNC_ITEM_ARRAY         /* an array used as a function item,
                                 * see xp3FuncItemFromArray() */
} xp3FuncItemKind;

/* The focus a context-dependent function captured where it was made */
typedef struct {
    xp3Item item;               /* one reference, if present */
    int present;
    uint64_t position;
    uint64_t size;
} xp3CapturedFocus;

/*
 * A function item. Like atomic values, it is reference counted and
 * never changes after it is made; its count is not atomic. It holds a
 * reference to the expression whose evaluation made it, so that the
 * tree, the copies of the static context and the constants it refers
 * to stay valid as long as the item does. The values it keeps hold
 * constants of that expression only (doc/DESIGN.md 4.1).
 */
struct _xp3FuncItem {
    int refs;
    xp3FuncItem *next;          /* while it is freed: the next item to
                                 * free (xp3PendingFree()) */
    xp3FuncItemKind kind;
    int arity;
    xp3Expr *expr;              /* one reference; NULL for a map or an
                                 * array */
    xp3Clock clock;             /* the current dateTime and implicit
                                 * timezone where it was made: of inline
                                 * functions, and of named functions
                                 * that captured their context */
    union {
        struct {
            const xp3FuncInfo *info; /* NULL for a constructor function */
            int type;           /* of a constructor function: the
                                 * target type, see xp3ConstructorType() */
            const xmlChar *uri; /* NULL for no namespace */
            const xmlChar *localName;
            const xmlChar *prefix; /* for fn:function-name, never NULL
                                 * for a name in a namespace */
            xp3Atomic *qname;   /* the xs:QName fn:function-lookup was
                                 * given, which holds the strings above,
                                 * or NULL if the tree holds them */
            int captured;       /* focus and clock were captured: the
                                 * function is focus-dependent or
                                 * context-dependent (F&O 3.1, 1.7.4) */
            xp3CapturedFocus focus;
        } named;
        struct {
            const xp3AstNode *node; /* the INLINE_FUNCTION */
            xp3Value **values;  /* the captured values, one per slot of
                                 * node->captures, each with a reference
                                 * or NULL for a variable without a
                                 * value; NULL if none */
        } inl;
        struct {
            xp3FuncItem *target; /* one reference */
            xp3Value **args;    /* target->arity of them: the fixed
                                 * arguments, converted, each with a
                                 * reference, and NULL for each
                                 * placeholder */
        } partial;
        struct {
            xp3FuncItem *target; /* one reference */
            const xp3AstNode *test; /* the typed FUNCTION_TEST */
            const xp3FuncItem *original; /* the first item of the
                                 * chain of coerced items that isn't
                                 * coerced, which target keeps; it
                                 * has the name */
        } coerced;
        xp3Map *map;            /* one reference */
        xp3Array *array;        /* one reference */
    } u;
};

/*
 * A parameter or result type of a function item: a type of the
 * function table, or one written in the tree, of which node is then
 * the item type. type.kind is EMPTY_SEQUENCE_TYPE for
 * empty-sequence(), otherwise the kind of the item type.
 */
typedef struct {
    xp3FuncType type;
    const xp3AstNode *node;     /* NULL for a type of the table, unless
                                 * xp3FuncResultTest() gives it in
                                 * full, and for the default item()* */
    const xp3Expr *expr;        /* whose tree holds node, for function
                                 * items coerced to it; NULL if not
                                 * known */
} xp3SigType;

xp3FuncItem *
xp3FuncItemNew(xp3FuncItemKind kind, const xp3Expr *expr, int arity);

xp3FuncItem *
xp3FuncItemRef(xp3FuncItem *func);

void
xp3FuncItemUnref(xp3FuncItem *func);

void
xp3FuncItemDrop(xp3FuncItem *func, xp3Pending *pending);

void
xp3FuncItemFree(xp3FuncItem *func, xp3Pending *pending);

xp3FuncItem *
xp3FuncItemFromMap(xp3Map *map);

xp3FuncItem *
xp3FuncItemFromArray(xp3Array *array);

xp3Item
xp3ItemFromFunction(xp3FuncItem *func);

int
xp3FuncItemName(const xp3FuncItem *func, const xmlChar **uri,
                const xmlChar **localName, const xmlChar **prefix);

void
xp3FuncItemParamType(const xp3FuncItem *func, int index, xp3SigType *type);

void
xp3FuncItemResultType(const xp3FuncItem *func, xp3SigType *type);

void
xp3SigTypeFromTree(const xp3AstNode *seqType, xp3SigType *type);

const xmlChar *
xp3FuncNamePrefix(const xmlChar *uri, const xmlChar *written);

#endif /* XP3_XP3FUNCITEM_H */
