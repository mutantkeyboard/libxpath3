/*
 * xp3fnhof.c: the functions on functions and the higher-order
 * functions
 *
 * Implementations of functions of F&O 3.1,
 * https://www.w3.org/TR/2017/REC-xpath-functions-31-20170321/, bound
 * to their signatures in xp3func.c: fn:function-lookup,
 * fn:function-name and fn:function-arity (16.1.1 to 16.1.3), which
 * look function items up and read them (xp3funcitem.h), and
 * fn:for-each, fn:filter, fn:fold-left, fn:fold-right,
 * fn:for-each-pair and fn:apply (16.2.1 to 16.2.5 and 16.2.7), which
 * call them.
 * fn:sort (16.2.6) is in xp3fnseq.c, beside the comparisons it shares
 * with fn:min and fn:max.
 *
 * The evaluator makes and calls function items (xp3eval.c). A
 * higher-order function gets its function argument as function(*),
 * checks its arity before the first call, also for empty input, and
 * converts each value it returns to the result type of the test F&O
 * gives the parameter (D80). Each call counts a step and a level of
 * the evaluation's depth, as a dynamic call does; the functions loop
 * over their input and never recurse per item. They are eager like the
 * rest of the evaluator: every call is made, in input order, or from
 * the end for fn:fold-right, and the first error stops the work (D82).
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <limits.h>
#include <stdint.h>

#include <libxml/xmlmemory.h>
#include <libxml/xmlstring.h>

#include "private/xp3array.h"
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
 * or the empty sequence for one without a name, an inline function, a
 * partial application, a map (17.2) or an array, which is no named
 * function either (D91). A coerced function has the name of the one
 * it wraps, and a coerced map or array none.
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
    if (func.kind != XP3_ITEM_FUNCTION)
        return(xp3ValueEmpty());
    named = xp3FuncItemName(func.u.function, &uri, &localName, &prefix);
    if (!named)
        return(xp3ValueEmpty());
    return(xp3FuncAtomic(call, xp3AtomicNewQName(uri, prefix, localName)));
}

/**
 * fn:function-arity#1 (F&O 3.1, 16.1.3): the number of arguments a
 * function item takes, 1 for a map (17.2) or an array, whose signature
 * is function(xs:integer) as item()* (17.3).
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
    if (func.kind != XP3_ITEM_FUNCTION)
        return(xp3FuncAtomic(call, xp3AtomicNewInteger(1)));
    return(xp3FuncAtomic(call,
                         xp3AtomicNewInteger(func.u.function->arity)));
}

/*
 * Higher-order functions
 */

/* Call a function item with one item as its only argument. Takes over
 * the item's reference. Returns the value, or NULL after recording an
 * error. */
static xp3Value *
callWithItem(xp3FuncCall *call, xp3FuncItem *func, xp3Item item) {
    xp3Value *arg = xp3ValueSingle(item);

    if (arg == NULL) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(NULL);
    }
    return(xp3FuncCallItem(call, func, &arg, 1));
}

/* Call a function item with two items as its arguments. Takes over
 * their references. */
static xp3Value *
callWithPair(xp3FuncCall *call, xp3FuncItem *func, xp3Item first,
             xp3Item second) {
    xp3Value *args[2];

    args[0] = xp3ValueSingle(first);
    args[1] = xp3ValueSingle(second);
    if ((args[0] == NULL) || (args[1] == NULL)) {
        xp3ValueUnref(args[0]);
        xp3ValueUnref(args[1]);
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(NULL);
    }
    return(xp3FuncCallItem(call, func, args, 2));
}

/* Call the function of a fold with the accumulated value and an item,
 * in the order of the fold: ($acc, $item) for fn:fold-left, ($item,
 * $acc) for fn:fold-right. Takes over both references. */
static xp3Value *
callFold(xp3FuncCall *call, xp3FuncItem *func, xp3Value *acc, xp3Item item,
         int right) {
    xp3Value *args[2];
    xp3Value *value = xp3ValueSingle(item);

    if (value == NULL) {
        xp3ValueUnref(acc);
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(NULL);
    }
    if (right) {
        args[0] = value;
        args[1] = acc;
    } else {
        args[0] = acc;
        args[1] = value;
    }
    return(xp3FuncCallItem(call, func, args, 2));
}

/* Add the items of a value a call returned to a result being built,
 * counting a step per item, and release the value. Returns 0, or -1
 * after recording an error. */
static int
addValue(xp3FuncCall *call, xp3SeqBuilder *builder, xp3Value *value) {
    xp3Iter iter;
    xp3Item item;
    int found;

    if (xp3FuncSteps(call, xp3ValueCount(value)) < 0) {
        xp3ValueUnref(value);
        return(-1);
    }
    xp3IterInit(&iter, value);
    while ((found = xp3IterNext(&iter, &item)) > 0) {
        if (xp3FuncBuilderAdd(call, builder, item) < 0) {
            xp3ValueUnref(value);
            return(-1);
        }
    }
    xp3ValueUnref(value);
    if (found < 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    return(0);
}

/**
 * fn:for-each#2 (F&O 3.1, 16.2.1): the values of $action called on
 * each item, in order, concatenated.
 *
 * @param call   the call
 * @param args   $seq (item()*) and $action (function(item()) as
 *               item()*)
 * @param count  2
 * @returns the values, or NULL on error
 */
xp3Value *
xp3FnForEach(xp3FuncCall *call, xp3Value **args, int count) {
    xp3FuncItem *func;
    xp3SeqBuilder builder;
    xp3Iter iter;
    xp3Item item;
    int found;

    (void) count;
    func = xp3FuncFunctionArg(call, args[1], 2, 1,
                              "function(item()) as item()*");
    if (func == NULL)
        return(NULL);
    xp3FuncBuilderInit(call, &builder);
    xp3IterInit(&iter, args[0]);
    while ((found = xp3IterNext(&iter, &item)) > 0) {
        xp3Value *value = callWithItem(call, func, item);

        if ((value == NULL) || (addValue(call, &builder, value) < 0))
            goto error;
    }
    if (found < 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        goto error;
    }
    xp3FuncItemUnref(func);
    return(xp3FuncBuilderFinish(call, &builder));

error:
    xp3FuncItemUnref(func);
    xp3SeqBuilderClear(&builder);
    return(NULL);
}

/**
 * fn:filter#2 (F&O 3.1, 16.2.2): the items for which $f returns true,
 * in order. Each value $f returns is converted to xs:boolean by the
 * function conversion rules: an untyped 'true' is true, an untyped
 * 'yes' is FORG0001, and a string, a number, the empty sequence or two
 * booleans are XPTY0004.
 *
 * @param call   the call
 * @param args   $seq (item()*) and $f (function(item()) as
 *               xs:boolean)
 * @param count  2
 * @returns the items, or NULL on error
 */
xp3Value *
xp3FnFilter(xp3FuncCall *call, xp3Value **args, int count) {
    static const xp3FuncType boolean = {
        XP3_AST_ATOMIC_TYPE, XP3_TYPE_BOOLEAN, XP3_OCC_ONE
    };
    xp3FuncItem *func;
    xp3SeqBuilder builder;
    xp3Iter iter;
    xp3Item item;
    int found;

    (void) count;
    func = xp3FuncFunctionArg(call, args[1], 2, 1,
                              "function(item()) as xs:boolean");
    if (func == NULL)
        return(NULL);
    xp3FuncBuilderInit(call, &builder);
    xp3IterInit(&iter, args[0]);
    while ((found = xp3IterNext(&iter, &item)) > 0) {
        xp3Value *value = callWithItem(call, func, xp3ItemRef(item));
        int keep;

        if (value != NULL)
            value = xp3FuncConvertResult(call, func, value, &boolean);
        if (value == NULL) {
            xp3ItemUnref(item);
            goto error;
        }
        /* Converted: one xs:boolean */
        keep = value->u.single.u.atomic->u.boolean;
        xp3ValueUnref(value);
        if (!keep) {
            xp3ItemUnref(item);
            continue;
        }
        if (xp3FuncBuilderAdd(call, &builder, item) < 0)
            goto error;
    }
    if (found < 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        goto error;
    }
    xp3FuncItemUnref(func);
    return(xp3FuncBuilderFinish(call, &builder));

error:
    xp3FuncItemUnref(func);
    xp3SeqBuilderClear(&builder);
    return(NULL);
}

/**
 * fn:fold-left#3 (F&O 3.1, 16.2.3): $f($f($zero, $seq[1]), $seq[2])
 * and so on, from the first item to the last; $zero for empty input.
 * A loop, not the recursion of the spec's definition, so that long
 * input stays within the depth limit.
 *
 * @param call   the call
 * @param args   $seq (item()*), $zero (item()*) and $f
 *               (function(item()*, item()) as item()*)
 * @param count  3
 * @returns the accumulated value, or NULL on error
 */
xp3Value *
xp3FnFoldLeft(xp3FuncCall *call, xp3Value **args, int count) {
    xp3FuncItem *func;
    xp3Value *acc;
    xp3Iter iter;
    xp3Item item;
    int found = 0;

    (void) count;
    func = xp3FuncFunctionArg(call, args[2], 3, 2,
                              "function(item()*, item()) as item()*");
    if (func == NULL)
        return(NULL);
    acc = xp3ValueRef(args[1]);
    xp3IterInit(&iter, args[0]);
    while ((acc != NULL) && ((found = xp3IterNext(&iter, &item)) > 0))
        acc = callFold(call, func, acc, item, 0);
    xp3FuncItemUnref(func);
    if ((acc != NULL) && (found < 0)) {
        xp3ValueUnref(acc);
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(NULL);
    }
    return(acc);
}

/**
 * fn:fold-right#3 (F&O 3.1, 16.2.4): $f($seq[1], $f($seq[2], ...
 * $zero)), so $f is called on the last item first, and on the first
 * one last; $zero for empty input. A loop from the end of the input.
 *
 * @param call   the call
 * @param args   $seq (item()*), $zero (item()*) and $f
 *               (function(item(), item()*) as item()*)
 * @param count  3
 * @returns the accumulated value, or NULL on error
 */
xp3Value *
xp3FnFoldRight(xp3FuncCall *call, xp3Value **args, int count) {
    uint64_t index = xp3ValueCount(args[0]);
    xp3FuncItem *func;
    xp3Value *acc;

    (void) count;
    func = xp3FuncFunctionArg(call, args[2], 3, 2,
                              "function(item(), item()*) as item()*");
    if (func == NULL)
        return(NULL);
    acc = xp3ValueRef(args[1]);
    while ((acc != NULL) && (index > 0)) {
        xp3Item item;

        index--;
        if (xp3ValueItemAt(args[0], index, &item) <= 0) {
            xp3ValueUnref(acc);
            acc = NULL;
            xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
            break;
        }
        acc = callFold(call, func, acc, item, 1);
    }
    xp3FuncItemUnref(func);
    return(acc);
}

/**
 * fn:for-each-pair#3 (F&O 3.1, 16.2.5): the values of $action called
 * on the items of $seq1 and $seq2 at each position, in order,
 * concatenated, up to the end of the shorter sequence.
 *
 * @param call   the call
 * @param args   $seq1 and $seq2 (item()*), and $action
 *               (function(item(), item()) as item()*)
 * @param count  3
 * @returns the values, or NULL on error
 */
xp3Value *
xp3FnForEachPair(xp3FuncCall *call, xp3Value **args, int count) {
    uint64_t length = xp3ValueCount(args[0]);
    xp3FuncItem *func;
    xp3SeqBuilder builder;
    uint64_t i;

    (void) count;
    func = xp3FuncFunctionArg(call, args[2], 3, 2,
                              "function(item(), item()) as item()*");
    if (func == NULL)
        return(NULL);
    if (xp3ValueCount(args[1]) < length)
        length = xp3ValueCount(args[1]);
    xp3FuncBuilderInit(call, &builder);
    for (i = 0; i < length; i++) {
        xp3Item first;
        xp3Item second;
        xp3Value *value;

        if (xp3ValueItemAt(args[0], i, &first) <= 0) {
            xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
            goto error;
        }
        if (xp3ValueItemAt(args[1], i, &second) <= 0) {
            xp3ItemUnref(first);
            xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
            goto error;
        }
        value = callWithPair(call, func, first, second);
        if ((value == NULL) || (addValue(call, &builder, value) < 0))
            goto error;
    }
    xp3FuncItemUnref(func);
    return(xp3FuncBuilderFinish(call, &builder));

error:
    xp3FuncItemUnref(func);
    xp3SeqBuilderClear(&builder);
    return(NULL);
}

/* The most arguments fn:apply passes from an array on the stack; more
 * get an array of their own */
#define XP3_APPLY_ARGS 8

/**
 * fn:apply#2 (F&O 3.1, 16.2.7): $function called with the members of
 * $array as its arguments, as a dynamic call would, so each is
 * converted by the function conversion rules to the type of its
 * parameter. An arity other than the size of the array raises
 * FOAP0001, before any argument is converted (D91). $function may be a
 * map or an array, as apply([10, 20], [2]) is 20.
 *
 * @param call   the call
 * @param args   $function (function(*)) and $array (array(*))
 * @param count  2
 * @returns the value of the call, or NULL on error
 */
xp3Value *
xp3FnApply(xp3FuncCall *call, xp3Value **args, int count) {
    /* Converted to array(*): one array */
    const xp3Array *array = args[1]->u.single.u.array;
    xp3Value *fixed[XP3_APPLY_ARGS];
    xp3Value **values = fixed;
    xp3FuncItem *func;
    xp3Value *result;
    size_t i;

    (void) count;
    func = xp3FuncFunctionArg(call, args[0], 1, -1, "function(*)");
    if (func == NULL)
        return(NULL);
    if ((size_t) func->arity != array->size) {
        xp3FuncError(call, XP3_ERR_FOAP0001, "fn:apply calls a function "
                     "of arity %d with %lu arguments",
                     func->arity, (unsigned long) array->size);
        xp3FuncItemUnref(func);
        return(NULL);
    }
    if (array->size > XP3_APPLY_ARGS) {
        values = NULL;
        if (array->size <= SIZE_MAX / sizeof(xp3Value *))
            values = xmlMalloc(array->size * sizeof(xp3Value *));
        if (values == NULL) {
            xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
            xp3FuncItemUnref(func);
            return(NULL);
        }
    }
    for (i = 0; i < array->size; i++)
        values[i] = xp3ValueRef(array->members[i]);
    result = xp3FuncCallItem(call, func, values, func->arity);
    if (values != fixed)
        xmlFree(values);
    xp3FuncItemUnref(func);
    return(result);
}
