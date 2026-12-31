/*
 * xp3funcitem.c: function items
 *
 * The value of a function item (XDM 3.1, 2.8.1) and what can be read
 * from it without evaluating: its name, arity and signature. Making
 * and calling them is the evaluator's part (xp3eval.c).
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <string.h>

#include <libxml/xmlmemory.h>
#include <libxml/xmlstring.h>

#include "private/xp3array.h"
#include "private/xp3funcitem.h"
#include "private/xp3map.h"
#include "private/xp3static.h"

/**
 * Make a function item of a kind, with one reference, whose variant
 * the caller fills in. It holds a reference to the expression.
 *
 * @param kind   the kind
 * @param expr   the expression of the evaluation that makes it
 * @param arity  the number of arguments it takes
 * @returns the item, or NULL if memory allocation failed
 */
xp3FuncItem *
xp3FuncItemNew(xp3FuncItemKind kind, const xp3Expr *expr, int arity) {
    xp3FuncItem *func = xmlMalloc(sizeof(*func));

    if (func == NULL)
        return(NULL);
    memset(func, 0, sizeof(*func));
    func->refs = 1;
    func->kind = kind;
    func->arity = arity;
    func->expr = xp3ExprRef(expr);
    return(func);
}

/**
 * Add a reference to a function item.
 *
 * @param func  the item
 * @returns func
 */
xp3FuncItem *
xp3FuncItemRef(xp3FuncItem *func) {
    func->refs++;
    return(func);
}

/*
 * Freeing function items
 *
 * An item can hold others: the target of a partial application or a
 * coerced function, a captured value, a captured focus item, a map,
 * an array.
 * Chains of them have no bound on their length (doc/DESIGN.md 7.3), so
 * freeing them doesn't recurse: an item whose last reference goes
 * while another is freed is put on a list, and xp3PendingFree() frees
 * the items of the list in a loop.
 */

/**
 * Release a reference to a function item while another item is freed:
 * if it was the last, the item is added to pending, for the loop of
 * xp3PendingFree() to free. NULL is ignored.
 *
 * @param func     the item
 * @param pending  the items to free
 */
void
xp3FuncItemDrop(xp3FuncItem *func, xp3Pending *pending) {
    if ((func == NULL) || (--func->refs > 0))
        return;
    func->next = pending->funcs;
    pending->funcs = func;
}

/* Release each value of an array, adding the items whose last
 * reference goes to pending, and free the array */
static void
dropValues(xp3Value **values, int count, xp3Pending *pending) {
    int i;

    if (values == NULL)
        return;
    for (i = 0; i < count; i++)
        xp3ValueDrop(values[i], pending);
    xmlFree(values);
}

/**
 * Free a function item whose last reference went, adding the items
 * whose last reference it held to pending. Only xp3PendingFree() calls
 * it.
 *
 * @param func     the item
 * @param pending  the items to free
 */
void
xp3FuncItemFree(xp3FuncItem *func, xp3Pending *pending) {
    switch (func->kind) {
        case XP3_FUNC_ITEM_NAMED:
            if (func->u.named.qname != NULL)
                xp3AtomicUnref(func->u.named.qname);
            if (func->u.named.focus.present)
                xp3ItemDrop(func->u.named.focus.item, pending);
            break;
        case XP3_FUNC_ITEM_INLINE:
            if (func->u.inl.node != NULL)
                dropValues(func->u.inl.values, func->u.inl.node->op,
                           pending);
            break;
        case XP3_FUNC_ITEM_PARTIAL:
            if (func->u.partial.target != NULL)
                dropValues(func->u.partial.args,
                           func->u.partial.target->arity, pending);
            xp3FuncItemDrop(func->u.partial.target, pending);
            break;
        case XP3_FUNC_ITEM_COERCED:
            xp3FuncItemDrop(func->u.coerced.target, pending);
            break;
        case XP3_FUNC_ITEM_MAP:
            xp3MapDrop(func->u.map, pending);
            break;
        case XP3_FUNC_ITEM_ARRAY:
            xp3ArrayDrop(func->u.array, pending);
            break;
    }
    xp3ExprUnref(func->expr);
    xmlFree(func);
}

/**
 * Release a reference to a function item, freeing it with the last,
 * and with it every item that only it held, in a loop. NULL is
 * ignored.
 *
 * @param func  the item
 */
void
xp3FuncItemUnref(xp3FuncItem *func) {
    xp3Pending pending = { NULL, NULL, NULL };

    xp3FuncItemDrop(func, &pending);
    xp3PendingFree(&pending);
}

/**
 * Make the function item of a map, for where a map is used as a
 * function item: partially applied, coerced to a typed function test,
 * or given to a higher-order function. Calling it is map:get (XPath
 * 3.1, 3.11.1.2). It holds no expression: maps hold no constants
 * (xp3map.h).
 *
 * @param map  the map, which gets a reference
 * @returns the item with one reference, or NULL if memory allocation
 *          failed
 */
xp3FuncItem *
xp3FuncItemFromMap(xp3Map *map) {
    xp3FuncItem *func = xmlMalloc(sizeof(*func));

    if (func == NULL)
        return(NULL);
    memset(func, 0, sizeof(*func));
    func->refs = 1;
    func->kind = XP3_FUNC_ITEM_MAP;
    func->arity = 1;
    func->u.map = xp3MapRef(map);
    return(func);
}

/**
 * Make the function item of an array, as xp3FuncItemFromMap() does for
 * a map. Calling it is array:get (XPath 3.1, 3.11.2.2). It holds no
 * expression: arrays hold no constants (xp3array.h).
 *
 * @param array  the array, which gets a reference
 * @returns the item with one reference, or NULL if memory allocation
 *          failed
 */
xp3FuncItem *
xp3FuncItemFromArray(xp3Array *array) {
    xp3FuncItem *func = xmlMalloc(sizeof(*func));

    if (func == NULL)
        return(NULL);
    memset(func, 0, sizeof(*func));
    func->refs = 1;
    func->kind = XP3_FUNC_ITEM_ARRAY;
    func->arity = 1;
    func->u.array = xp3ArrayRef(array);
    return(func);
}

/**
 * Make an item for a function item. Takes over the reference.
 *
 * @param func  the function item
 * @returns the item
 */
xp3Item
xp3ItemFromFunction(xp3FuncItem *func) {
    xp3Item item;

    item.kind = XP3_ITEM_FUNCTION;
    item.u.function = func;
    return(item);
}

/**
 * Get the name of a function item, as fn:function-name returns it
 * (F&O 3.1, 16.1.2): the name of a named function, that of the
 * original of a coerced function (XPath 3.1, 3.1.5.3), and none for
 * inline functions (3.1.7), partial applications (3.1.5.1), maps
 * (F&O 3.1, 17.2) and arrays, which are no named functions either
 * (D91). The strings belong to the item.
 *
 * @param func       the item
 * @param uri        set to the namespace URI, or NULL; may be NULL
 * @param localName  set to the local name, or NULL; may be NULL
 * @param prefix     set to the prefix, or NULL; may be NULL
 * @returns 1 if the item has a name, 0 if not
 */
int
xp3FuncItemName(const xp3FuncItem *func, const xmlChar **uri,
                const xmlChar **localName, const xmlChar **prefix) {
    const xmlChar *nameUri = NULL;
    const xmlChar *nameLocal = NULL;
    const xmlChar *namePrefix = NULL;

    if (func->kind == XP3_FUNC_ITEM_COERCED)
        func = func->u.coerced.original;
    if (func->kind == XP3_FUNC_ITEM_NAMED) {
        nameUri = func->u.named.uri;
        nameLocal = func->u.named.localName;
        namePrefix = func->u.named.prefix;
    }
    if (uri != NULL)
        *uri = nameUri;
    if (localName != NULL)
        *localName = nameLocal;
    if (prefix != NULL)
        *prefix = namePrefix;
    return(nameLocal != NULL);
}

/* The type item()*, which inline functions have where none is
 * declared */
static void
defaultType(xp3SigType *type) {
    type->type.kind = XP3_AST_ANY_ITEM_TYPE;
    type->type.type = 0;
    type->type.occurrence = XP3_OCC_ZERO_OR_MORE;
    type->node = NULL;
    type->expr = NULL;
}

/* A type of the function table */
static void
tableType(const xp3FuncType *from, xp3SigType *type) {
    type->type = *from;
    type->node = NULL;
    type->expr = NULL;
}

/**
 * Get the type of a SEQUENCE_TYPE or EMPTY_SEQUENCE_TYPE node of the
 * tree. Its expression is not known here: the caller sets it.
 *
 * @param seqType  the node
 * @param type     set to the type
 */
void
xp3SigTypeFromTree(const xp3AstNode *seqType, xp3SigType *type) {
    type->expr = NULL;
    if (seqType->kind == XP3_AST_EMPTY_SEQUENCE_TYPE) {
        type->type.kind = XP3_AST_EMPTY_SEQUENCE_TYPE;
        type->type.type = 0;
        type->type.occurrence = XP3_OCC_ZERO_OR_MORE;
        type->node = NULL;
        return;
    }
    type->type.kind = seqType->first->kind;
    type->type.type = seqType->first->op;
    type->type.occurrence = (xp3Occurrence) seqType->op;
    type->node = seqType->first;
}

/* The child of a node at a 0-based position, or NULL */
static const xp3AstNode *
childAt(const xp3AstNode *node, int index) {
    const xp3AstNode *child = node->first;

    while ((child != NULL) && (index-- > 0))
        child = child->next;
    return(child);
}

/*
 * The result type of a constructor function (F&O 3.1, 18.1 and
 * 18.3): T? for an atomic or union type T, and the item type of a
 * list type with *.
 */
static void
constructorResult(int target, xp3SigType *type) {
    type->type.kind = XP3_AST_ATOMIC_TYPE;
    type->type.type = target;
    type->type.occurrence = XP3_OCC_OPTIONAL;
    type->node = NULL;
    type->expr = NULL;
    if (target == XP3_SCHEMA_NMTOKENS)
        type->type.type = XP3_TYPE_NMTOKEN;
    else if (target == XP3_SCHEMA_IDREFS)
        type->type.type = XP3_TYPE_IDREF;
    else if (target == XP3_SCHEMA_ENTITIES)
        type->type.type = XP3_TYPE_ENTITY;
    else
        return;
    type->type.occurrence = XP3_OCC_ZERO_OR_MORE;
}

/**
 * Get the type of a parameter of a function item, from its signature
 * (XDM 3.1, 2.8.1): the declared one, item()* if none is declared, the
 * one of the function table, xs:anyAtomicType? for a constructor
 * function, for a coerced function the one it was coerced to, and
 * xs:anyAtomicType for a map, whose signature is
 * function(xs:anyAtomicType) as item()* (XPath 3.1, 2.5.5.8), and
 * xs:integer for an array, whose signature is
 * function(xs:integer) as item()* (2.5.5.9).
 *
 * @param func   the item
 * @param index  the 0-based parameter, less than the arity
 * @param type   set to the type
 */
void
xp3FuncItemParamType(const xp3FuncItem *func, int index, xp3SigType *type) {
    const xp3FuncInfo *info;
    const xp3AstNode *param;
    int i;

    /* A partial application has the type of its target's index-th
     * placeholder. Its target is never a partial application
     * (xp3eval.c), but this doesn't rely on it. */
    while (func->kind == XP3_FUNC_ITEM_PARTIAL) {
        for (i = 0; i < func->u.partial.target->arity; i++) {
            if (func->u.partial.args[i] != NULL)
                continue;
            if (index == 0)
                break;
            index--;
        }
        index = i;
        func = func->u.partial.target;
    }
    switch (func->kind) {
        case XP3_FUNC_ITEM_NAMED:
            info = func->u.named.info;
            if (info == NULL) {
                type->type.kind = XP3_AST_ATOMIC_TYPE;
                type->type.type = XP3_TYPE_ANY_ATOMIC;
                type->type.occurrence = XP3_OCC_OPTIONAL;
                type->node = NULL;
                type->expr = NULL;
                return;
            }
            /* A variadic function's further parameters are like its
             * last */
            if (index >= info->arity)
                index = info->arity - 1;
            tableType(&info->params[index], type);
            return;
        case XP3_FUNC_ITEM_INLINE:
            param = childAt(func->u.inl.node, index);
            if (param->first != NULL)
                xp3SigTypeFromTree(param->first, type);
            else
                defaultType(type);
            type->expr = func->expr;
            return;
        case XP3_FUNC_ITEM_PARTIAL:
            /* not reached */
            defaultType(type);
            return;
        case XP3_FUNC_ITEM_COERCED:
            xp3SigTypeFromTree(childAt(func->u.coerced.test, index), type);
            type->expr = func->expr;
            return;
        case XP3_FUNC_ITEM_MAP:
            type->type.kind = XP3_AST_ATOMIC_TYPE;
            type->type.type = XP3_TYPE_ANY_ATOMIC;
            type->type.occurrence = XP3_OCC_ONE;
            type->node = NULL;
            type->expr = NULL;
            return;
        case XP3_FUNC_ITEM_ARRAY:
            type->type.kind = XP3_AST_ATOMIC_TYPE;
            type->type.type = XP3_TYPE_INTEGER;
            type->type.occurrence = XP3_OCC_ONE;
            type->node = NULL;
            type->expr = NULL;
            return;
    }
}

/**
 * Get the result type of a function item, from its signature, as
 * xp3FuncItemParamType() does.
 *
 * @param func  the item
 * @param type  set to the type
 */
void
xp3FuncItemResultType(const xp3FuncItem *func, xp3SigType *type) {
    const xp3AstNode *child;

    /* A partial application has the result type of its target */
    while (func->kind == XP3_FUNC_ITEM_PARTIAL)
        func = func->u.partial.target;
    switch (func->kind) {
        case XP3_FUNC_ITEM_NAMED:
            if (func->u.named.info == NULL) {
                constructorResult(func->u.named.type, type);
                return;
            }
            tableType(&func->u.named.info->result, type);
            /* Where the table keeps only the kind of a map type */
            type->node = xp3FuncResultTest(func->u.named.info);
            return;
        case XP3_FUNC_ITEM_INLINE:
            /* PARAM..., the optional result type, the body */
            defaultType(type);
            for (child = func->u.inl.node->first; child->next != NULL;
                 child = child->next) {
                if (child->kind != XP3_AST_PARAM)
                    xp3SigTypeFromTree(child, type);
            }
            type->expr = func->expr;
            return;
        case XP3_FUNC_ITEM_PARTIAL:
            /* not reached */
            defaultType(type);
            return;
        case XP3_FUNC_ITEM_COERCED:
            xp3SigTypeFromTree(func->u.coerced.test->last, type);
            type->expr = func->expr;
            return;
        case XP3_FUNC_ITEM_MAP:
        case XP3_FUNC_ITEM_ARRAY:
            defaultType(type);
            return;
    }
}

/**
 * The prefix fn:function-name gives the name of a function item:
 * "fn" in the namespace of the built-in functions, else the prefix it
 * was written with, else the prefix bound to the namespace in a new
 * static context, else "ns0".
 *
 * @param uri      the namespace URI of the name
 * @param written  the prefix written, or NULL
 * @returns the prefix, static or written
 */
const xmlChar *
xp3FuncNamePrefix(const xmlChar *uri, const xmlChar *written) {
    static const struct {
        const char *uri;
        const char *prefix;
    } conventional[] = {
        { XP3_NS_XS, "xs" },
        { XP3_NS_MATH, "math" },
        { XP3_NS_MAP, "map" },
        { XP3_NS_ARRAY, "array" }
    };
    size_t i;

    if (xmlStrEqual(uri, BAD_CAST XP3_NS_FN))
        return(BAD_CAST "fn");
    if (written != NULL)
        return(written);
    for (i = 0; i < sizeof(conventional) / sizeof(conventional[0]); i++) {
        if (xmlStrEqual(uri, BAD_CAST conventional[i].uri))
            return(BAD_CAST conventional[i].prefix);
    }
    return(BAD_CAST "ns0");
}
