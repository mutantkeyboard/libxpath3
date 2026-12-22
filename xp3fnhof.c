/*
 * xp3fnhof.c: the functions on functions
 *
 * Implementations of the functions on function items of F&O 3.1,
 * https://www.w3.org/TR/2017/REC-xpath-functions-31-20170321/, bound
 * to their signatures in xp3func.c: fn:function-lookup,
 * fn:function-name and fn:function-arity (16.1.1 to 16.1.3). The
 * evaluator makes and calls function items (xp3eval.c); these only
 * look them up and read them (xp3funcitem.h).
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <limits.h>
#include <stdint.h>

#include <libxml/xmlstring.h>

#include "private/xp3decimal.h"
#include "private/xp3error.h"
#include "private/xp3func.h"
#include "private/xp3funcitem.h"
#include "private/xp3static.h"
#include "private/xp3value.h"

/* Get the only item of an argument converted to a type without an
 * occurrence indicator, with a reference. A range of one integer
 * allocates it. Returns 0, or -1 after recording an error. */
static int
argItem(xp3FuncCall *call, const xp3Value *value, xp3Item *item) {
    if (xp3ValueItemAt(value, 0, item) <= 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    return(0);
}

/**
 * fn:function-lookup#2 (F&O 3.1, 16.1.1): the function item that a
 * named function reference with this name and arity would give where
 * the call is evaluated, with the focus and clock of the call if the
 * function depends on them; the empty sequence if there is no such
 * function. Built-in functions of the language level, the extension
 * functions of the static context (D73) and constructor functions are
 * found; xs:NOTATION, xs:anyAtomicType and xs:anySimpleType have none.
 * An arity beyond the range of int names no function, except for a
 * function that takes any number of arguments, fn:concat, for which it
 * raises FOAR0002, as concat#N does.
 *
 * @param call   the call
 * @param args   $name (xs:QName) and $arity (xs:integer)
 * @param count  2
 * @returns the function item or the empty sequence, or NULL on error
 */
xp3Value *
xp3FnFunctionLookup(xp3FuncCall *call, xp3Value **args, int count) {
    xp3LanguageLevel level = xp3FuncLevel(call);
    const xp3FuncInfo *info;
    const xmlChar *uri;
    const xmlChar *localName;
    xp3Item name;
    xp3Item number;
    xp3Value *result = NULL;
    int64_t arity;
    int type = 0;

    (void) count;
    if (argItem(call, args[0], &name) < 0)
        return(NULL);
    if (argItem(call, args[1], &number) < 0) {
        xp3ItemUnref(name);
        return(NULL);
    }
    uri = name.u.atomic->u.qname.uri;
    localName = name.u.atomic->u.qname.local;
    if (xp3DecimalToInt64(number.u.atomic->u.dec, &arity) < 0) {
        if (xp3DecimalSign(number.u.atomic->u.dec) < 0)
            arity = -1;
        else
            arity = INT64_MAX;
    }
    xp3ItemUnref(number);

    if ((arity < 0) || (arity > INT_MAX)) {
        if ((arity > INT_MAX) &&
            (xp3FuncLookup(uri, localName, INT_MAX, level) != NULL))
            xp3FuncError(call, XP3_ERR_FOAR0002, "the arity is too large "
                         "for fn:function-lookup");
        else
            result = xp3ValueEmpty();
        xp3ItemUnref(name);
        return(result);
    }

    info = xp3FuncLookup(uri, localName, (int) arity, level);
    if (info == NULL)
        info = xp3FuncFindExtension(call, uri, localName, (int) arity);
    if (info == NULL) {
        type = xp3ConstructorType(uri, localName, level);
        if ((type < 0) || (arity != 1)) {
            xp3ItemUnref(name);
            return(xp3ValueEmpty());
        }
    }
    result = xp3FuncNamedItem(call, info, (int) arity, type, name.u.atomic);
    xp3ItemUnref(name);
    return(result);
}

/**
 * fn:function-name#1 (F&O 3.1, 16.1.2): the name of a function item,
 * or the empty sequence for one without a name, an inline function or
 * a partial application. A coerced function has the name of the one
 * it wraps.
 *
 * @param call   the call
 * @param args   $func (function(*))
 * @param count  1
 * @returns an xs:QName or the empty sequence, or NULL on error
 */
xp3Value *
xp3FnFunctionName(xp3FuncCall *call, xp3Value **args, int count) {
    const xmlChar *uri;
    const xmlChar *localName;
    const xmlChar *prefix;
    xp3Item func;
    int named;

    (void) count;
    if (argItem(call, args[0], &func) < 0)
        return(NULL);
    /* The argument holds the item, and so its name */
    xp3ItemUnref(func);
    if (func.kind != XP3_ITEM_FUNCTION) {
        xp3FuncError(call, XP3_ERR_UNSUPPORTED, "fn:function-name of maps "
                     "and arrays is not implemented yet");
        return(NULL);
    }
    named = xp3FuncItemName(func.u.function, &uri, &localName, &prefix);
    if (!named)
        return(xp3ValueEmpty());
    return(xp3FuncAtomic(call, xp3AtomicNewQName(uri, prefix, localName)));
}

/**
 * fn:function-arity#1 (F&O 3.1, 16.1.3): the number of arguments a
 * function item takes.
 *
 * @param call   the call
 * @param args   $func (function(*))
 * @param count  1
 * @returns an xs:integer, or NULL on error
 */
xp3Value *
xp3FnFunctionArity(xp3FuncCall *call, xp3Value **args, int count) {
    xp3Item func;

    (void) count;
    if (argItem(call, args[0], &func) < 0)
        return(NULL);
    xp3ItemUnref(func);
    if (func.kind != XP3_ITEM_FUNCTION) {
        xp3FuncError(call, XP3_ERR_UNSUPPORTED, "fn:function-arity of maps "
                     "and arrays is not implemented yet");
        return(NULL);
    }
    return(xp3FuncAtomic(call,
                         xp3AtomicNewInteger(func.u.function->arity)));
}
