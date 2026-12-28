/*
 * xp3fnarray.c: the functions on arrays
 *
 * Implementations of functions of F&O 3.1,
 * https://www.w3.org/TR/2017/REC-xpath-functions-31-20170321/, bound
 * to their signatures in xp3func.c: array:size, array:get, array:put,
 * array:append, array:subarray, array:remove, array:insert-before,
 * array:head, array:tail, array:reverse, array:join, array:for-each,
 * array:filter, array:fold-left, array:fold-right, array:for-each-pair
 * and array:flatten (17.3.1 to 17.3.16 and 17.3.18). array:sort
 * (17.3.17) is in xp3fnseq.c, beside fn:sort, whose code it shares.
 *
 * The arrays themselves are in xp3array.c. A function that makes an
 * array builds it in one pass with an array builder, which counts a
 * step per member, also per member it keeps of another array (D90).
 * The higher-order functions call their function argument as those
 * of xp3fnhof.c do (D80): its arity is checked before the first call,
 * also for an empty array, members are passed as whole sequences, and
 * the folds are loops.
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <stdint.h>
#include <string.h>

#include <libxml/xmlmemory.h>

#include "private/xp3array.h"
#include "private/xp3decimal.h"
#include "private/xp3error.h"
#include "private/xp3func.h"
#include "private/xp3funcitem.h"
#include "private/xp3types.h"
#include "private/xp3value.h"

/* The array of an argument converted to array(*), borrowed from it */
static const xp3Array *
argArray(const xp3Value *value) {
    return(value->u.single.u.array);
}

/* Get the xs:integer of an argument converted to xs:integer, with a
 * reference. A range of one integer allocates it. Returns NULL after
 * recording an error. */
static xp3Atomic *
argInteger(xp3FuncCall *call, const xp3Value *value) {
    xp3Item item;

    if (xp3ValueItemAt(value, 0, &item) <= 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(NULL);
    }
    return(item.u.atomic);
}

/* Record that a position given to a function is outside the array.
 * Returns -1. */
static int
positionError(xp3FuncCall *call, const char *name, size_t limit) {
    xp3FuncError(call, XP3_ERR_FOAY0001, "a position given to array:%s "
                 "is outside 1 to %lu", name, (unsigned long) limit);
    return(-1);
}

/* The 0-based index of a position, an xs:integer, if it is one of 1 to
 * limit [err:FOAY0001]. Returns 0, or -1 after recording an error. */
static int
atomicPosition(xp3FuncCall *call, const xp3Atomic *position, size_t limit,
               const char *name, size_t *index) {
    if (!xp3ArrayPosition(position, limit, index))
        return(positionError(call, name, limit));
    return(0);
}

/* The 0-based index of a position argument converted to xs:integer, as
 * atomicPosition() gives it */
static int
argPosition(xp3FuncCall *call, const xp3Value *value, size_t limit,
            const char *name, size_t *index) {
    xp3Atomic *position = argInteger(call, value);
    int ret;

    if (position == NULL)
        return(-1);
    ret = atomicPosition(call, position, limit, name, index);
    xp3AtomicUnref(position);
    return(ret);
}

/* Add the members of an array from first up to end to an array being
 * built. Returns 0, or -1 after recording an error. */
static int
addMembers(xp3FuncCall *call, xp3ArrayBuilder *builder,
           const xp3Array *array, size_t first, size_t end) {
    size_t i;

    for (i = first; i < end; i++) {
        if (xp3FuncArrayAddMember(call, builder, array, i) < 0)
            return(-1);
    }
    return(0);
}

/* Finish an array being built, or clear it after an error (ret < 0).
 * Returns the array, or NULL on error. */
static xp3Value *
finishArray(xp3FuncCall *call, xp3ArrayBuilder *builder, int ret) {
    if (ret < 0) {
        xp3ArrayBuilderClear(builder);
        return(NULL);
    }
    return(xp3FuncArrayFinish(call, builder));
}

/*
 * Reading arrays
 */

/**
 * array:size#1 (F&O 3.1, 17.3.1): the number of members.
 *
 * @param call   the call
 * @param args   $array (array(*))
 * @param count  1
 * @returns an xs:integer, or NULL on error
 */
xp3Value *
xp3FnArraySize(xp3FuncCall *call, xp3Value **args, int count) {
    (void) count;
    return(xp3FuncAtomic(call, xp3AtomicNewInteger(
        (int64_t) argArray(args[0])->size)));
}

/**
 * array:get#2 (F&O 3.1, 17.3.2): the member at a position, which must
 * be one of 1 to the size [err:FOAY0001].
 *
 * @param call   the call
 * @param args   $array (array(*)) and $position (xs:integer)
 * @param count  2
 * @returns the member, or NULL on error
 */
xp3Value *
xp3FnArrayGet(xp3FuncCall *call, xp3Value **args, int count) {
    const xp3Array *array = argArray(args[0]);
    size_t index;

    (void) count;
    if (argPosition(call, args[1], array->size, "get", &index) < 0)
        return(NULL);
    return(xp3ValueRef(array->members[index]));
}

/**
 * array:head#1 (F&O 3.1, 17.3.8): the first member, all of it; FOAY0001
 * for the empty array.
 *
 * @param call   the call
 * @param args   $array (array(*))
 * @param count  1
 * @returns the member, or NULL on error
 */
xp3Value *
xp3FnArrayHead(xp3FuncCall *call, xp3Value **args, int count) {
    const xp3Array *array = argArray(args[0]);

    (void) count;
    if (array->size == 0) {
        xp3FuncError(call, XP3_ERR_FOAY0001, "array:head of the empty "
                     "array");
        return(NULL);
    }
    return(xp3ValueRef(array->members[0]));
}

/*
 * Making arrays
 */

/**
 * array:put#3 (F&O 3.1, 17.3.3): the array with the member at a
 * position replaced by $member. The position must be one of 1 to the
 * size [err:FOAY0001], so array:put on the empty array always fails.
 *
 * @param call   the call
 * @param args   $array (array(*)), $position (xs:integer) and $member
 *               (item()*)
 * @param count  3
 * @returns the array, or NULL on error
 */
xp3Value *
xp3FnArrayPut(xp3FuncCall *call, xp3Value **args, int count) {
    const xp3Array *array = argArray(args[0]);
    xp3ArrayBuilder builder;
    size_t index;
    int ret;

    (void) count;
    if (argPosition(call, args[1], array->size, "put", &index) < 0)
        return(NULL);
    xp3FuncArrayBuilderInit(call, &builder);
    ret = addMembers(call, &builder, array, 0, index);
    if (ret == 0)
        ret = xp3FuncArrayAdd(call, &builder, xp3ValueRef(args[2]));
    if (ret == 0)
        ret = addMembers(call, &builder, array, index + 1, array->size);
    return(finishArray(call, &builder, ret));
}

/**
 * array:append#2 (F&O 3.1, 17.3.4): the array with $appendage as a new
 * last member, so array:append([], ()) is [()].
 *
 * @param call   the call
 * @param args   $array (array(*)) and $appendage (item()*)
 * @param count  2
 * @returns the array, or NULL on error
 */
xp3Value *
xp3FnArrayAppend(xp3FuncCall *call, xp3Value **args, int count) {
    const xp3Array *array = argArray(args[0]);
    xp3ArrayBuilder builder;
    int ret;

    (void) count;
    xp3FuncArrayBuilderInit(call, &builder);
    ret = addMembers(call, &builder, array, 0, array->size);
    if (ret == 0)
        ret = xp3FuncArrayAdd(call, &builder, xp3ValueRef(args[1]));
    return(finishArray(call, &builder, ret));
}

/*
 * Get the length argument of array:subarray, an xs:integer, as the
 * number of members after the start, at index first: FOAY0002 if it is
 * negative, then FOAY0001 if the subarray would end past the array.
 * The sum is never computed, so it can't overflow. Returns 0, or -1
 * after recording an error.
 */
static int
subarrayLength(xp3FuncCall *call, const xp3Value *value,
               const xp3Array *array, size_t first, size_t *length) {
    xp3Atomic *atomic = argInteger(call, value);
    int64_t number;
    int fits;

    if (atomic == NULL)
        return(-1);
    if (xp3DecimalSign(atomic->u.dec) < 0) {
        xp3AtomicUnref(atomic);
        xp3FuncError(call, XP3_ERR_FOAY0002, "the length given to "
                     "array:subarray is negative");
        return(-1);
    }
    fits = (xp3DecimalToInt64(atomic->u.dec, &number) == 0);
    xp3AtomicUnref(atomic);
    /* first is at most the size */
    if (!fits || ((uint64_t) number > array->size - first)) {
        xp3FuncError(call, XP3_ERR_FOAY0001, "the subarray would end past "
                     "the array of %lu members",
                     (unsigned long) array->size);
        return(-1);
    }
    *length = (size_t) number;
    return(0);
}

/**
 * array:subarray#2 and #3 (F&O 3.1, 17.3.5): the members from $start,
 * $length of them, or to the end without it. The checks follow Saxon,
 * where the spec gives no order (D91): $start must be one of 1 to the
 * size + 1 [err:FOAY0001], then $length not negative [err:FOAY0002],
 * then $start + $length at most the size + 1 [err:FOAY0001].
 *
 * @param call   the call
 * @param args   $array (array(*)), $start and $length (xs:integer)
 * @param count  2 or 3
 * @returns the array, or NULL on error
 */
xp3Value *
xp3FnArraySubarray(xp3FuncCall *call, xp3Value **args, int count) {
    const xp3Array *array = argArray(args[0]);
    xp3ArrayBuilder builder;
    size_t first;
    size_t length;

    if (argPosition(call, args[1], array->size + 1, "subarray",
                    &first) < 0)
        return(NULL);
    length = array->size - first;
    if ((count > 2) &&
        (subarrayLength(call, args[2], array, first, &length) < 0))
        return(NULL);
    xp3FuncArrayBuilderInit(call, &builder);
    return(finishArray(call, &builder,
                       addMembers(call, &builder, array, first,
                                  first + length)));
}

/**
 * array:remove#2 (F&O 3.1, 17.3.6): the array without the members at
 * the positions given, in any order; a position given twice removes
 * one member. Every position must be one of 1 to the size
 * [err:FOAY0001], so none can be given for the empty array. Each
 * position counts a step.
 *
 * @param call   the call
 * @param args   $array (array(*)) and $positions (xs:integer*)
 * @param count  2
 * @returns the array, or NULL on error
 */
xp3Value *
xp3FnArrayRemove(xp3FuncCall *call, xp3Value **args, int count) {
    const xp3Array *array = argArray(args[0]);
    xp3ArrayBuilder builder;
    unsigned char *removed;
    xp3Iter iter;
    xp3Item position;
    size_t index;
    size_t i;
    int found;
    int ret = 0;

    (void) count;
    if (xp3ValueCount(args[1]) == 0)
        return(xp3ValueRef(args[0]));
    if (xp3FuncSteps(call, xp3ValueCount(args[1])) < 0)
        return(NULL);
    if (array->size == 0) {
        positionError(call, "remove", 0);
        return(NULL);
    }
    removed = xmlMalloc(array->size);
    if (removed == NULL) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(NULL);
    }
    memset(removed, 0, array->size);
    xp3IterInit(&iter, args[1]);
    while ((ret == 0) && ((found = xp3IterNext(&iter, &position)) != 0)) {
        if (found < 0) {
            xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
            ret = -1;
            break;
        }
        ret = atomicPosition(call, position.u.atomic, array->size,
                             "remove", &index);
        xp3ItemUnref(position);
        if (ret == 0)
            removed[index] = 1;
    }
    xp3FuncArrayBuilderInit(call, &builder);
    for (i = 0; (ret == 0) && (i < array->size); i++) {
        if (!removed[i])
            ret = xp3FuncArrayAddMember(call, &builder, array, i);
    }
    xmlFree(removed);
    return(finishArray(call, &builder, ret));
}

/**
 * array:insert-before#3 (F&O 3.1, 17.3.7): the array with $member as a
 * new member at a position, which must be one of 1 to the size + 1
 * [err:FOAY0001]; the size + 1 appends it.
 *
 * @param call   the call
 * @param args   $array (array(*)), $position (xs:integer) and $member
 *               (item()*)
 * @param count  3
 * @returns the array, or NULL on error
 */
xp3Value *
xp3FnArrayInsertBefore(xp3FuncCall *call, xp3Value **args, int count) {
    const xp3Array *array = argArray(args[0]);
    xp3ArrayBuilder builder;
    size_t index;
    int ret;

    (void) count;
    if (argPosition(call, args[1], array->size + 1, "insert-before",
                    &index) < 0)
        return(NULL);
    xp3FuncArrayBuilderInit(call, &builder);
    ret = addMembers(call, &builder, array, 0, index);
    if (ret == 0)
        ret = xp3FuncArrayAdd(call, &builder, xp3ValueRef(args[2]));
    if (ret == 0)
        ret = addMembers(call, &builder, array, index, array->size);
    return(finishArray(call, &builder, ret));
}

/**
 * array:tail#1 (F&O 3.1, 17.3.9): the array without its first member;
 * FOAY0001 for the empty array.
 *
 * @param call   the call
 * @param args   $array (array(*))
 * @param count  1
 * @returns the array, or NULL on error
 */
xp3Value *
xp3FnArrayTail(xp3FuncCall *call, xp3Value **args, int count) {
    const xp3Array *array = argArray(args[0]);
    xp3ArrayBuilder builder;

    (void) count;
    if (array->size == 0) {
        xp3FuncError(call, XP3_ERR_FOAY0001, "array:tail of the empty "
                     "array");
        return(NULL);
    }
    xp3FuncArrayBuilderInit(call, &builder);
    return(finishArray(call, &builder,
                       addMembers(call, &builder, array, 1, array->size)));
}

/**
 * array:reverse#1 (F&O 3.1, 17.3.10): the members in reverse order.
 *
 * @param call   the call
 * @param args   $array (array(*))
 * @param count  1
 * @returns the array, or NULL on error
 */
xp3Value *
xp3FnArrayReverse(xp3FuncCall *call, xp3Value **args, int count) {
    const xp3Array *array = argArray(args[0]);
    xp3ArrayBuilder builder;
    size_t i;
    int ret = 0;

    (void) count;
    xp3FuncArrayBuilderInit(call, &builder);
    for (i = array->size; (ret == 0) && (i > 0); i--)
        ret = xp3FuncArrayAddMember(call, &builder, array, i - 1);
    return(finishArray(call, &builder, ret));
}

/**
 * array:join#1 (F&O 3.1, 17.3.11): the members of the arrays given, in
 * order, one level deep; the empty array for none.
 *
 * @param call   the call
 * @param args   $arrays (array(*)*)
 * @param count  1
 * @returns the array, or NULL on error
 */
xp3Value *
xp3FnArrayJoin(xp3FuncCall *call, xp3Value **args, int count) {
    xp3ArrayBuilder builder;
    xp3Iter iter;
    xp3Item item;
    int found;
    int ret = 0;

    (void) count;
    xp3FuncArrayBuilderInit(call, &builder);
    xp3IterInit(&iter, args[0]);
    while ((ret == 0) && ((found = xp3IterNext(&iter, &item)) != 0)) {
        if (found < 0) {
            xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
            ret = -1;
            break;
        }
        /* Converted: arrays only */
        ret = addMembers(call, &builder, item.u.array, 0,
                         item.u.array->size);
        xp3ItemUnref(item);
    }
    return(finishArray(call, &builder, ret));
}

/*
 * Higher-order functions
 */

/* Call a function item with a member of an array as its only argument.
 * Returns the value, or NULL after recording an error. */
static xp3Value *
callWithMember(xp3FuncCall *call, xp3FuncItem *func, const xp3Array *array,
               size_t index) {
    xp3Value *arg = xp3ValueRef(array->members[index]);

    return(xp3FuncCallItem(call, func, &arg, 1));
}

/* Call a function item with two values. Takes over their references.
 * Returns the value, or NULL after recording an error. */
static xp3Value *
callWithTwo(xp3FuncCall *call, xp3FuncItem *func, xp3Value *first,
            xp3Value *second) {
    xp3Value *args[2];

    args[0] = first;
    args[1] = second;
    return(xp3FuncCallItem(call, func, args, 2));
}

/**
 * array:for-each#2 (F&O 3.1, 17.3.12): an array of the values of
 * $action called on each member, in order.
 *
 * @param call   the call
 * @param args   $array (array(*)) and $action (function(item()*) as
 *               item()*)
 * @param count  2
 * @returns the array, or NULL on error
 */
xp3Value *
xp3FnArrayForEach(xp3FuncCall *call, xp3Value **args, int count) {
    const xp3Array *array = argArray(args[0]);
    xp3ArrayBuilder builder;
    xp3FuncItem *func;
    size_t i;
    int ret = 0;

    (void) count;
    func = xp3FuncFunctionArg(call, args[1], 2, 1,
                              "function(item()*) as item()*");
    if (func == NULL)
        return(NULL);
    xp3FuncArrayBuilderInit(call, &builder);
    for (i = 0; (ret == 0) && (i < array->size); i++) {
        xp3Value *value = callWithMember(call, func, array, i);

        if (value == NULL)
            ret = -1;
        else
            ret = xp3FuncArrayAdd(call, &builder, value);
    }
    xp3FuncItemUnref(func);
    return(finishArray(call, &builder, ret));
}

/**
 * array:filter#2 (F&O 3.1, 17.3.13): an array of the members for which
 * $function returns true, in order. Each value $function returns is
 * converted to xs:boolean by the function conversion rules, so an
 * untyped 'true' is true and anything but one xs:boolean is XPTY0004;
 * there is no effective boolean value. The definition in the spec is
 * broken: it appends a member to an array where it means an array of
 * one member, and calls nothing; this follows its summary and
 * examples.
 *
 * @param call   the call
 * @param args   $array (array(*)) and $function (function(item()*) as
 *               xs:boolean)
 * @param count  2
 * @returns the array, or NULL on error
 */
xp3Value *
xp3FnArrayFilter(xp3FuncCall *call, xp3Value **args, int count) {
    static const xp3FuncType boolean = {
        XP3_AST_ATOMIC_TYPE, XP3_TYPE_BOOLEAN, XP3_OCC_ONE
    };
    const xp3Array *array = argArray(args[0]);
    xp3ArrayBuilder builder;
    xp3FuncItem *func;
    size_t i;
    int ret = 0;

    (void) count;
    func = xp3FuncFunctionArg(call, args[1], 2, 1,
                              "function(item()*) as xs:boolean");
    if (func == NULL)
        return(NULL);
    xp3FuncArrayBuilderInit(call, &builder);
    for (i = 0; (ret == 0) && (i < array->size); i++) {
        xp3Value *value = callWithMember(call, func, array, i);
        int keep;

        if (value != NULL)
            value = xp3FuncConvertResult(call, func, value, &boolean);
        if (value == NULL) {
            ret = -1;
            break;
        }
        /* Converted: one xs:boolean */
        keep = value->u.single.u.atomic->u.boolean;
        xp3ValueUnref(value);
        if (keep)
            ret = xp3FuncArrayAddMember(call, &builder, array, i);
    }
    xp3FuncItemUnref(func);
    return(finishArray(call, &builder, ret));
}

/**
 * array:fold-left#3 (F&O 3.1, 17.3.14): $function($function($zero,
 * $array(1)), $array(2)) and so on, from the first member to the
 * last; $zero for the empty array. A loop.
 *
 * @param call   the call
 * @param args   $array (array(*)), $zero (item()*) and $function
 *               (function(item()*, item()*) as item()*)
 * @param count  3
 * @returns the accumulated value, or NULL on error
 */
xp3Value *
xp3FnArrayFoldLeft(xp3FuncCall *call, xp3Value **args, int count) {
    const xp3Array *array = argArray(args[0]);
    xp3FuncItem *func;
    xp3Value *acc;
    size_t i;

    (void) count;
    func = xp3FuncFunctionArg(call, args[2], 3, 2,
                              "function(item()*, item()*) as item()*");
    if (func == NULL)
        return(NULL);
    acc = xp3ValueRef(args[1]);
    for (i = 0; (acc != NULL) && (i < array->size); i++)
        acc = callWithTwo(call, func, acc, xp3ValueRef(array->members[i]));
    xp3FuncItemUnref(func);
    return(acc);
}

/**
 * array:fold-right#3 (F&O 3.1, 17.3.15): $function($array(1),
 * $function($array(2), ... $zero)), so $function is called on the
 * last member first; $zero for the empty array. A loop from the end.
 *
 * @param call   the call
 * @param args   $array (array(*)), $zero (item()*) and $function
 *               (function(item()*, item()*) as item()*)
 * @param count  3
 * @returns the accumulated value, or NULL on error
 */
xp3Value *
xp3FnArrayFoldRight(xp3FuncCall *call, xp3Value **args, int count) {
    const xp3Array *array = argArray(args[0]);
    xp3FuncItem *func;
    xp3Value *acc;
    size_t i;

    (void) count;
    func = xp3FuncFunctionArg(call, args[2], 3, 2,
                              "function(item()*, item()*) as item()*");
    if (func == NULL)
        return(NULL);
    acc = xp3ValueRef(args[1]);
    for (i = array->size; (acc != NULL) && (i > 0); i--)
        acc = callWithTwo(call, func, xp3ValueRef(array->members[i - 1]),
                          acc);
    xp3FuncItemUnref(func);
    return(acc);
}

/**
 * array:for-each-pair#3 (F&O 3.1, 17.3.16): an array of the values of
 * $function called on the members of both arrays at each position, in
 * order, up to the end of the shorter array. The definition in the
 * spec calls array:concat, which doesn't exist; this follows its
 * summary and examples.
 *
 * @param call   the call
 * @param args   $array1 and $array2 (array(*)), and $function
 *               (function(item()*, item()*) as item()*)
 * @param count  3
 * @returns the array, or NULL on error
 */
xp3Value *
xp3FnArrayForEachPair(xp3FuncCall *call, xp3Value **args, int count) {
    const xp3Array *array1 = argArray(args[0]);
    const xp3Array *array2 = argArray(args[1]);
    size_t length = array1->size;
    xp3ArrayBuilder builder;
    xp3FuncItem *func;
    size_t i;
    int ret = 0;

    (void) count;
    func = xp3FuncFunctionArg(call, args[2], 3, 2,
                              "function(item()*, item()*) as item()*");
    if (func == NULL)
        return(NULL);
    if (array2->size < length)
        length = array2->size;
    xp3FuncArrayBuilderInit(call, &builder);
    for (i = 0; (ret == 0) && (i < length); i++) {
        xp3Value *value = callWithTwo(call, func,
                                      xp3ValueRef(array1->members[i]),
                                      xp3ValueRef(array2->members[i]));

        if (value == NULL)
            ret = -1;
        else
            ret = xp3FuncArrayAdd(call, &builder, value);
    }
    xp3FuncItemUnref(func);
    return(finishArray(call, &builder, ret));
}

/*
 * array:flatten
 */

/* Add the items of a value to a sequence being built, an array as the
 * items of its members, at any depth. Each item counts a step, and
 * each array a level of the depth (D92). Returns 0, or -1 after
 * recording an error. */
static int
flattenValue(xp3FuncCall *call, xp3SeqBuilder *builder,
             const xp3Value *value) {
    xp3Iter iter;
    xp3Item item;
    int found;
    int ret = 0;

    if (xp3FuncSteps(call, xp3ValueCount(value)) < 0)
        return(-1);
    xp3IterInit(&iter, value);
    while ((ret == 0) && ((found = xp3IterNext(&iter, &item)) != 0)) {
        size_t i;

        if (found < 0) {
            xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
            return(-1);
        }
        if (item.kind != XP3_ITEM_ARRAY) {
            ret = xp3FuncBuilderAdd(call, builder, item);
            continue;
        }
        if (xp3FuncEnter(call) < 0) {
            xp3ItemUnref(item);
            return(-1);
        }
        for (i = 0; (ret == 0) && (i < item.u.array->size); i++)
            ret = flattenValue(call, builder, item.u.array->members[i]);
        xp3FuncLeave(call);
        xp3ItemUnref(item);
    }
    return(ret);
}

/**
 * array:flatten#1 (F&O 3.1, 17.3.18): the items of $input with every
 * array replaced by the items of its members, at any depth. Nodes,
 * atomic values, maps and other function items stay as they are: this
 * is not atomization.
 *
 * @param call   the call
 * @param args   $input (item()*)
 * @param count  1
 * @returns the items, or NULL on error
 */
xp3Value *
xp3FnArrayFlatten(xp3FuncCall *call, xp3Value **args, int count) {
    xp3SeqBuilder builder;

    (void) count;
    xp3FuncBuilderInit(call, &builder);
    if (flattenValue(call, &builder, args[0]) < 0) {
        xp3SeqBuilderClear(&builder);
        return(NULL);
    }
    return(xp3FuncBuilderFinish(call, &builder));
}
