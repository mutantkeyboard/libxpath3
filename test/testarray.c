/*
 * testarray.c: tests for arrays, the flat lists of xp3array.c
 *
 * The tests use arrays through xp3array.h: the builder and its limits,
 * members copied out of constants, members shared with another array,
 * positions, and freeing a deep chain without recursion.
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <libxml/parser.h>
#include <libxml/xmlmemory.h>

#include "private/xp3array.h"
#include "private/xp3decimal.h"
#include "private/xp3types.h"
#include "private/xp3value.h"
#include "testalloc.h"
#include "testtap.h"

static void
check(int cond, const char *what) {
    xp3TestCheck(cond, what);
}

/*
 * Members
 */

/* The range n to n, or NULL */
static xp3Value *
number(int64_t n) {
    xp3Value *value = NULL;

    if (xp3ValueRange(n, n, &value) != XP3_ERR_OK)
        return(NULL);
    return(value);
}

/* A sequence of one xs:string, or NULL */
static xp3Value *
string(const char *str) {
    xp3Atomic *atomic = xp3AtomicNewString(XP3_TYPE_STRING, BAD_CAST str,
                                           strlen(str));

    if (atomic == NULL)
        return(NULL);
    return(xp3ValueSingle(xp3ItemFromAtomic(atomic)));
}

/* An xs:integer from its digits, or NULL */
static xp3Atomic *
integer(const char *digits) {
    xp3Decimal *dec = NULL;

    if (xp3DecimalParse(BAD_CAST digits, strlen(digits), 0, &dec) !=
        XP3_ERR_OK)
        return(NULL);
    return(xp3AtomicNewDecimal(XP3_TYPE_INTEGER, dec));
}

/* The integer of a member that is a range of one, or -1 */
static int64_t
memberNumber(const xp3Array *array, size_t index) {
    const xp3Value *member;

    if ((array == NULL) || (index >= array->size))
        return(-1);
    member = array->members[index];
    if ((member->shape != XP3_SEQ_RANGE) ||
        (member->u.range.first != member->u.range.last))
        return(-1);
    return(member->u.range.first);
}

/* Whether the members of array are first, first + 1 ... count of them */
static int
hasNumbers(const xp3Array *array, int64_t first, size_t count) {
    size_t i;

    if ((array == NULL) || (array->size != count))
        return(0);
    for (i = 0; i < count; i++) {
        if (memberNumber(array, i) != first + (int64_t) i)
            return(0);
    }
    return(1);
}

/* An array of the numbers 1 to count, or NULL */
static xp3Array *
numbers(size_t count) {
    xp3ArrayBuilder builder;
    xp3ArrayWork work = { 0, 0 };
    size_t i;

    xp3ArrayBuilderInit(&builder, XP3_MAX_SEQUENCE_ITEMS, 0);
    for (i = 0; i < count; i++) {
        if (xp3ArrayBuilderAdd(&builder, number((int64_t) i + 1), &work) !=
            XP3_ERR_OK) {
            xp3ArrayBuilderClear(&builder);
            return(NULL);
        }
    }
    return(xp3ArrayBuilderFinish(&builder));
}

/*
 * Building
 */

/* Members in order, through a list that grows; a step per member */
static void
testBuilding(void) {
    xp3ArrayBuilder builder;
    xp3ArrayWork work = { 0, 0 };
    xp3Array *array;
    size_t i;
    int ok = 1;

    xp3ArrayBuilderInit(&builder, XP3_MAX_SEQUENCE_ITEMS, 0);
    for (i = 0; i < 100; i++) {
        if (xp3ArrayBuilderAdd(&builder, number((int64_t) i + 1), &work) !=
            XP3_ERR_OK)
            ok = 0;
    }
    check(ok && (builder.count == 100) && (builder.cap >= 100),
          "100 members added");
    check((work.steps == 100) && (work.bytes == 0),
          "a step per member, no bytes copied");
    array = xp3ArrayBuilderFinish(&builder);
    check(hasNumbers(array, 1, 100), "the members in order");
    check((array != NULL) && (array->refs == 1) && (array->bytes == 0),
          "one reference, bytes not counted");
    check((builder.members == NULL) && (builder.count == 0) &&
          (builder.cap == 0), "the builder is empty after finishing");
    check(xp3ArrayRef(array) == array, "a reference added");
    check((array != NULL) && (array->refs == 2), "two references");
    xp3ArrayUnref(array);
    check((array != NULL) && (array->refs == 1), "one released");
    xp3ArrayUnref(array);
    xp3ArrayUnref(NULL);
    check(xp3ArrayRef(NULL) == NULL, "NULL ignored");
}

/* The empty array has no list */
static void
testEmpty(void) {
    xp3ArrayBuilder builder;
    xp3ArrayWork work = { 0, 0 };
    xp3Array *array;

    xp3ArrayBuilderInit(&builder, 0, 0);
    check(xp3ArrayBuilderAdd(&builder, number(1), &work) == XP3_ERR_LIMIT,
          "no member past a limit of 0");
    array = xp3ArrayBuilderFinish(&builder);
    check((array != NULL) && (array->size == 0) &&
          (array->members == NULL), "an empty array");
    xp3ArrayUnref(array);

    /* An empty member is a member */
    xp3ArrayBuilderInit(&builder, 1, 0);
    check(xp3ArrayBuilderAdd(&builder, xp3ValueEmpty(), &work) == XP3_ERR_OK,
          "the empty sequence added");
    array = xp3ArrayBuilderFinish(&builder);
    check((array != NULL) && (array->size == 1) &&
          (xp3ValueCount(array->members[0]) == 0),
          "an array of one empty member");
    xp3ArrayUnref(array);
}

/* Past the most members or bytes, a member is refused, released, and
 * the builder keeps what it has */
static void
testLimits(void) {
    xp3ArrayBuilder builder;
    xp3ArrayWork work = { 0, 0 };
    xp3Array *array;
    xp3Value *abc = string("abc");
    size_t size;

    xp3ArrayBuilderInit(&builder, 2, 0);
    check((xp3ArrayBuilderAdd(&builder, number(1), &work) == XP3_ERR_OK) &&
          (xp3ArrayBuilderAdd(&builder, number(2), &work) == XP3_ERR_OK),
          "two members within the limit");
    check(xp3ArrayBuilderAdd(&builder, number(3), &work) == XP3_ERR_LIMIT,
          "the third past the limit");
    array = xp3ArrayBuilderFinish(&builder);
    check(hasNumbers(array, 1, 2), "the builder kept two members");
    xp3ArrayUnref(array);

    if (abc == NULL) {
        check(0, "a string member");
        return;
    }
    size = xp3ValueBytes(abc, SIZE_MAX);
    check(size > 0, "a string has bytes");
    xp3ArrayBuilderInit(&builder, XP3_MAX_SEQUENCE_ITEMS, 2 * size + 1);
    check((xp3ArrayBuilderAdd(&builder, xp3ValueRef(abc), &work) ==
           XP3_ERR_OK) &&
          (xp3ArrayBuilderAdd(&builder, xp3ValueRef(abc), &work) ==
           XP3_ERR_OK), "two strings within the bytes");
    check(builder.bytes == 2 * size, "their bytes counted");
    check(xp3ArrayBuilderAdd(&builder, xp3ValueRef(abc), &work) ==
          XP3_ERR_LIMIT, "the third string past the bytes");
    check(xp3ArrayBuilderAdd(&builder, number(5), &work) == XP3_ERR_OK,
          "a range has no bytes");
    array = xp3ArrayBuilderFinish(&builder);
    check((array != NULL) && (array->size == 3) &&
          (array->bytes == 2 * size), "the array keeps its bytes");

    /* An array as a member counts the bytes it was built with */
    if (array != NULL) {
        xp3Value *nested = xp3ValueSingle(xp3ItemFromArray(array));

        check((nested != NULL) && (xp3ValueBytes(nested, SIZE_MAX) ==
                                   2 * size),
              "an array measures its bytes");
        xp3ValueUnref(nested);
    }
    check(abc->refs == 1, "the refused members were released");
    xp3ValueUnref(abc);
}

/* A constant of an expression is copied when it is added, so the
 * array outlives it; anything else is shared */
static void
testDetach(void) {
    xp3ArrayBuilder builder;
    xp3ArrayWork work = { 0, 0 };
    xp3Array *array = NULL;
    xp3Value *value = string("constant");
    xp3Value *constant = NULL;
    xp3Value *shared = string("shared");
    size_t size = 0;

    if (value != NULL)
        constant = xp3ValueMakeConstant(value);
    if ((constant == NULL) || (shared == NULL)) {
        check(0, "a constant to copy");
        goto done;
    }
    size = xp3ValueBytes(constant, SIZE_MAX);
    xp3ArrayBuilderInit(&builder, XP3_MAX_SEQUENCE_ITEMS, 0);
    check((xp3ArrayBuilderAdd(&builder, xp3ValueRef(constant), &work) ==
           XP3_ERR_OK) &&
          (xp3ArrayBuilderAdd(&builder, xp3ValueRef(shared), &work) ==
           XP3_ERR_OK), "a constant and a value added");
    check((work.steps == 4) && (work.bytes == size),
          "a step per member and per item looked at, and the bytes "
          "copied");
    array = xp3ArrayBuilderFinish(&builder);
    check((array != NULL) && (array->members[0] != constant) &&
          (array->members[0]->refs == 1),
          "the constant is copied");
    check((array != NULL) && (array->members[1] == shared) &&
          (shared->refs == 2), "the value is shared");
    xp3ValueFreeConstant(constant);
    constant = NULL;
    if (array != NULL) {
        xp3Item item;
        xmlChar *str = NULL;

        if (xp3ValueItemAt(array->members[0], 0, &item) > 0) {
            str = xp3AtomicToString(item.u.atomic);
            xp3ItemUnref(item);
        }
        check(xmlStrEqual(str, BAD_CAST "constant"),
              "the copy outlives the constant");
        xmlFree(str);
    }

done:
    xp3ArrayUnref(array);
    xp3ValueFreeConstant(constant);
    xp3ValueUnref(value);
    xp3ValueUnref(shared);
}

/* A member of another array is shared, with a step whatever its size */
static void
testAddMember(void) {
    xp3ArrayBuilder builder;
    xp3ArrayWork work = { 0, 0 };
    xp3Array *from = numbers(3);
    xp3Array *array;

    if (from == NULL) {
        check(0, "an array to take members from");
        return;
    }
    xp3ArrayBuilderInit(&builder, 2, 0);
    check((xp3ArrayBuilderAddMember(&builder, from, 2, &work) ==
           XP3_ERR_OK) &&
          (xp3ArrayBuilderAddMember(&builder, from, 0, &work) ==
           XP3_ERR_OK), "two members taken");
    check(xp3ArrayBuilderAddMember(&builder, from, 1, &work) ==
          XP3_ERR_LIMIT, "a third past the limit");
    check(work.steps == 3, "a step per member");
    array = xp3ArrayBuilderFinish(&builder);
    check((array != NULL) && (array->size == 2) &&
          (array->members[0] == from->members[2]) &&
          (array->members[1] == from->members[0]) &&
          (from->members[2]->refs == 2) && (from->members[1]->refs == 1),
          "the members are shared");
    xp3ArrayUnref(from);
    check((memberNumber(array, 0) == 3) && (memberNumber(array, 1) == 1),
          "they outlive the other array");
    xp3ArrayUnref(array);
}

/* Clearing releases what was added; the builder can start again */
static void
testClear(void) {
    xp3ArrayBuilder builder;
    xp3ArrayWork work = { 0, 0 };
    xp3Array *array;
    xp3Value *kept = number(7);
    int ok;

    xp3ArrayBuilderInit(&builder, XP3_MAX_SEQUENCE_ITEMS, 0);
    ok = (xp3ArrayBuilderAdd(&builder, number(1), &work) == XP3_ERR_OK) &&
         (xp3ArrayBuilderAdd(&builder, xp3ValueRef(kept), &work) ==
          XP3_ERR_OK);
    check(ok && (kept != NULL) && (kept->refs == 2), "members added");
    xp3ArrayBuilderClear(&builder);
    check((builder.members == NULL) && (builder.count == 0) &&
          (builder.cap == 0) && (builder.bytes == 0) &&
          (kept != NULL) && (kept->refs == 1), "the members released");
    check(xp3ArrayBuilderAdd(&builder, number(2), &work) == XP3_ERR_OK,
          "a member added after clearing");
    array = xp3ArrayBuilderFinish(&builder);
    check(hasNumbers(array, 2, 1), "the array of the new start");
    xp3ArrayUnref(array);
    xp3ValueUnref(kept);
}

/*
 * Positions
 */

static void
checkPosition(const char *digits, size_t limit, int allowed, size_t index) {
    xp3Atomic *position = integer(digits);
    size_t got = 999;
    int ok;

    if (position == NULL) {
        check(0, digits);
        return;
    }
    ok = (xp3ArrayPosition(position, limit, &got) == allowed);
    if (allowed)
        ok = ok && (got == index);
    else
        ok = ok && (got == 999);
    check(ok, digits);
    xp3AtomicUnref(position);
}

/* 1-based positions to 0-based indexes, within 1 to limit */
static void
testPositions(void) {
    checkPosition("1", 3, 1, 0);
    checkPosition("3", 3, 1, 2);
    checkPosition("4", 3, 0, 0);
    checkPosition("0", 3, 0, 0);
    checkPosition("-1", 3, 0, 0);
    checkPosition("1", 0, 0, 0);
    checkPosition("9223372036854775807", 3, 0, 0);
    checkPosition("-9223372036854775808", 3, 0, 0);
    checkPosition("99999999999999999999", 3, 0, 0);
    checkPosition("-99999999999999999999", 3, 0, 0);
}

/*
 * Freeing
 */

/* A chain of a million arrays, each the only member of the next, is
 * freed in a loop, not by recursion */
static void
testChain(void) {
    xp3Array *array = numbers(1);
    size_t i;

    for (i = 0; (i < 1000000) && (array != NULL); i++) {
        xp3ArrayBuilder builder;
        xp3ArrayWork work = { 0, 0 };
        xp3Value *member = xp3ValueSingle(xp3ItemFromArray(array));

        array = NULL;
        if (member == NULL)
            break;
        xp3ArrayBuilderInit(&builder, 1, 0);
        if (xp3ArrayBuilderAdd(&builder, member, &work) == XP3_ERR_OK)
            array = xp3ArrayBuilderFinish(&builder);
        else
            xp3ArrayBuilderClear(&builder);
    }
    check((array != NULL) && (i == 1000000), "a chain of a million arrays");
    xp3ArrayUnref(array);
}

/*
 * Allocation failures
 */

/* Build an array of a constant, a member of another array, and enough
 * ranges for the list to grow twice; on failure, NULL with the builder
 * cleared */
static xp3Array *
buildMixed(const xp3Value *constant, const xp3Array *from,
           xp3ErrCode *err) {
    xp3ArrayBuilder builder;
    xp3ArrayWork work = { 0, 0 };
    xp3Array *array;
    int64_t i;

    xp3ArrayBuilderInit(&builder, XP3_MAX_SEQUENCE_ITEMS, 0);
    *err = xp3ArrayBuilderAdd(&builder, xp3ValueRef((xp3Value *) constant),
                              &work);
    if (*err == XP3_ERR_OK)
        *err = xp3ArrayBuilderAddMember(&builder, from, 0, &work);
    for (i = 0; (i < 8) && (*err == XP3_ERR_OK); i++) {
        xp3Value *member = number(i);

        if (member == NULL)
            *err = XP3_ERR_NO_MEMORY;
        else
            *err = xp3ArrayBuilderAdd(&builder, member, &work);
    }
    if (*err != XP3_ERR_OK) {
        xp3ArrayBuilderClear(&builder);
        return(NULL);
    }
    array = xp3ArrayBuilderFinish(&builder);
    if (array == NULL)
        *err = XP3_ERR_NO_MEMORY;
    return(array);
}

static void
testAllocationFailures(void) {
    xp3Value *value = string("constant");
    xp3Value *constant = NULL;
    xp3Array *from = numbers(1);
    int i;

    if (value != NULL)
        constant = xp3ValueMakeConstant(value);
    if ((constant == NULL) || (from == NULL)) {
        check(0, "values for the allocation failures");
        goto done;
    }
    if (!xp3TestAllocInstall()) {
        xp3TestSkip("this libxml2 ignores xmlMemSetup()");
        xp3TestAllocRestore();
        goto done;
    }
    for (i = 0; i < 1000; i++) {
        xp3ErrCode err;
        xp3Array *array;
        int injected;

        xp3TestAllocFailAt(i);
        array = buildMixed(constant, from, &err);
        injected = xp3TestAllocFailed();
        xp3TestAllocFailAt(-1);

        if (!injected) {
            check((array != NULL) && (array->size == 10) &&
                  (memberNumber(array, 9) == 7),
                  "the array complete after allocation failures");
        } else if ((array != NULL) || (err != XP3_ERR_NO_MEMORY) ||
                   (from->members[0]->refs != 1)) {
            xp3TestFail("a failed allocation is NO_MEMORY and releases "
                        "the members, allocation %d", i);
        }
        xp3ArrayUnref(array);
        if (!injected)
            break;
    }
    check(i > 0 && i < 1000, "allocation failure points exercised");
    xp3TestAllocRestore();

done:
    xp3ArrayUnref(from);
    xp3ValueFreeConstant(constant);
    xp3ValueUnref(value);
}

int
main(void) {
    xmlInitParser();

    XP3_TEST_RUN(testBuilding);
    XP3_TEST_RUN(testEmpty);
    XP3_TEST_RUN(testLimits);
    XP3_TEST_RUN(testDetach);
    XP3_TEST_RUN(testAddMember);
    XP3_TEST_RUN(testClear);
    XP3_TEST_RUN(testPositions);
    XP3_TEST_RUN(testChain);
    XP3_TEST_RUN(testAllocationFailures);

    return(xp3TestDone());
}
