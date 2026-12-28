/**
 * @file
 *
 * @brief Arrays (internal)
 *
 * @copyright Copyright (C) 2026 Antonio Nešić (nesic.antonio@gmail.com).
 * See COPYING for the status of this software.
 *
 * @author Antonio Nešić (nesic.antonio@gmail.com)
 */

#ifndef XP3_XP3ARRAY_H
#define XP3_XP3ARRAY_H

#include <stddef.h>
#include <stdint.h>

#include "private/xp3error.h"
#include "private/xp3value.h"

/*
 * An array (XDM 3.1, 2.8.3): a flat list of members, each a sequence.
 * Like other values it is reference counted and immutable once built;
 * its count is not atomic. An array that differs from another in one
 * member is a new list that holds references to the other members,
 * so changing one member copies the pointers of all, not their values
 * (doc/DESIGN.md 4.1, D67, D90).
 *
 * An array holds no constants of a compiled expression: members are
 * copied out of them when they are added (xp3ArrayBuilderAdd()), as a
 * map's keys and values are (xp3map.h), so an array needs no
 * expression to keep alive and can outlive the one that made it.
 */

struct _xp3Array {
    int refs;
    xp3Array *next;             /* while it is freed: the next array to
                                 * free (xp3PendingFree()) */
    size_t size;                /* the number of members */
    size_t bytes;               /* the payload bytes of the members
                                 * (xp3ValueBytes()), counted only while
                                 * folding, see xp3ArrayBuilderInit() */
    xp3Value **members;         /* size of them, one reference each;
                                 * NULL for the empty array */
};

/*
 * The work of building an array, for the caller to count as steps
 * (doc/DESIGN.md 7.3): a step per member added and per item of a
 * member looked at, and the bytes of the constants copied out of an
 * expression. Adding to a builder adds to it.
 */
typedef struct {
    uint64_t steps;
    uint64_t bytes;
} xp3ArrayWork;

/*
 * An array being built. It owns its list of members alone and grows
 * it in place, so building an array of n members takes one pass.
 */
typedef struct {
    xp3Value **members;         /* count of them, one reference each */
    size_t count;
    size_t cap;
    size_t max;                 /* the most members */
    size_t maxBytes;            /* the most payload bytes, 0 for no
                                 * limit */
    size_t bytes;
} xp3ArrayBuilder;

/*
 * Arrays
 */
xp3Array *
xp3ArrayRef(xp3Array *array);

void
xp3ArrayUnref(xp3Array *array);

void
xp3ArrayDrop(xp3Array *array, xp3Pending *pending);

void
xp3ArrayFree(xp3Array *array, xp3Pending *pending);

xp3Item
xp3ItemFromArray(xp3Array *array);

int
xp3ArrayPosition(const xp3Atomic *position, size_t limit, size_t *index);

/*
 * Building
 */
void
xp3ArrayBuilderInit(xp3ArrayBuilder *builder, size_t max, size_t maxBytes);

xp3ErrCode
xp3ArrayBuilderAdd(xp3ArrayBuilder *builder, xp3Value *member,
                   xp3ArrayWork *work);

xp3ErrCode
xp3ArrayBuilderAddMember(xp3ArrayBuilder *builder, const xp3Array *array,
                         size_t index, xp3ArrayWork *work);

xp3Array *
xp3ArrayBuilderFinish(xp3ArrayBuilder *builder);

void
xp3ArrayBuilderClear(xp3ArrayBuilder *builder);

#endif /* XP3_XP3ARRAY_H */
