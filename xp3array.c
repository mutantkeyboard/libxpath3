/*
 * xp3array.c: arrays
 *
 * The array value of XDM 3.1, 2.8.3: a flat list of members, each a
 * sequence. Arrays are immutable; a changed array is a new list that
 * holds references to the members it keeps. An array being built
 * belongs to one builder, which grows its list in place, so building
 * an array of n members takes one pass (doc/DESIGN.md 4.1, D67, D90).
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <stddef.h>
#include <stdint.h>

#include <libxml/xmlmemory.h>

#include "private/xp3array.h"
#include "private/xp3decimal.h"
#include "private/xp3error.h"
#include "private/xp3value.h"

/*
 * Arrays
 */

/**
 * Add a reference to an array.
 *
 * @param array  the array, may be NULL
 * @returns array
 */
xp3Array *
xp3ArrayRef(xp3Array *array) {
    if ((array != NULL) && (array->refs >= 0))
        array->refs++;
    return(array);
}

/**
 * Release a reference to an array while another item is freed: if it
 * was the last, the array is added to pending, for the loop of
 * xp3PendingFree() to free. NULL is ignored.
 *
 * @param array    the array
 * @param pending  the items to free
 */
void
xp3ArrayDrop(xp3Array *array, xp3Pending *pending) {
    if ((array == NULL) || (array->refs < 0) || (--array->refs > 0))
        return;
    array->next = pending->arrays;
    pending->arrays = array;
}

/**
 * Free an array whose last reference went, and the members only it
 * holds. The arrays, maps and function items in its members whose
 * last reference goes are added to pending, so that arrays nested in
 * members to any depth are freed without recursion (D92). Only
 * xp3PendingFree() calls it.
 *
 * @param array    the array
 * @param pending  the items to free
 */
void
xp3ArrayFree(xp3Array *array, xp3Pending *pending) {
    size_t i;

    for (i = 0; i < array->size; i++)
        xp3ValueDrop(array->members[i], pending);
    xmlFree(array->members);
    xmlFree(array);
}

/**
 * Release a reference to an array, freeing it with the last, and with
 * it every item that only it held, in a loop. NULL is ignored.
 *
 * @param array  the array
 */
void
xp3ArrayUnref(xp3Array *array) {
    xp3Pending pending = { NULL, NULL, NULL };

    xp3ArrayDrop(array, &pending);
    xp3PendingFree(&pending);
}

/**
 * Make an item for an array. Takes over the reference.
 *
 * @param array  the array
 * @returns the item
 */
xp3Item
xp3ItemFromArray(xp3Array *array) {
    xp3Item item;

    item.kind = XP3_ITEM_ARRAY;
    item.u.array = array;
    return(item);
}

/**
 * Turn an xs:integer position, 1-based as in array:get, into a 0-based
 * index, if it is one of 1 to limit.
 *
 * @param position  the position, an xs:integer
 * @param limit     the highest position allowed
 * @param index     set to the index if it is allowed
 * @returns 1 if the position is allowed, otherwise 0
 */
int
xp3ArrayPosition(const xp3Atomic *position, size_t limit, size_t *index) {
    int64_t value;

    if (xp3DecimalToInt64(position->u.dec, &value) < 0)
        return(0);
    if ((value < 1) || ((uint64_t) value > limit))
        return(0);
    *index = (size_t) (value - 1);
    return(1);
}

/*
 * Building
 */

/**
 * Start building an empty array.
 *
 * @param builder   the builder
 * @param max       the most members the array may have
 * @param maxBytes  the most payload bytes (xp3ValueBytes()) of its
 *                  members, as a fold limits a sequence, or 0 for no
 *                  limit, which leaves them uncounted
 */
void
xp3ArrayBuilderInit(xp3ArrayBuilder *builder, size_t max, size_t maxBytes) {
    builder->members = NULL;
    builder->count = 0;
    builder->cap = 0;
    builder->max = max;
    builder->maxBytes = maxBytes;
    builder->bytes = 0;
}

/* Count a member against the limits, and make room for it. Sets
 * *bytes to its payload bytes, if they are counted. */
static xp3ErrCode
makeRoom(xp3ArrayBuilder *builder, const xp3Value *member, size_t *bytes) {
    xp3Value **members;
    size_t cap;

    *bytes = 0;
    if (builder->count >= builder->max)
        return(XP3_ERR_LIMIT);
    if (builder->maxBytes > 0) {
        size_t room = builder->maxBytes - builder->bytes;

        *bytes = xp3ValueBytes(member, room);
        if (*bytes > room)
            return(XP3_ERR_LIMIT);
    }
    if (builder->count < builder->cap)
        return(XP3_ERR_OK);
    cap = 4;
    if (builder->cap > 0)
        cap = builder->cap * 2;
    if (cap > SIZE_MAX / sizeof(xp3Value *))
        return(XP3_ERR_NO_MEMORY);
    members = xmlRealloc(builder->members, cap * sizeof(xp3Value *));
    if (members == NULL)
        return(XP3_ERR_NO_MEMORY);
    builder->members = members;
    builder->cap = cap;
    return(XP3_ERR_OK);
}

/**
 * Add a member to an array being built. The member is copied out of
 * the constants of a compiled expression (xp3ValueDetach()), which
 * counts the items looked at and the bytes copied as work, so that
 * arrays never hold constants. Takes over the reference, also on
 * failure.
 *
 * @param builder  the builder
 * @param member   the member
 * @param work     the work, to which this adds: a step for the
 *                 member, and one per item looked at
 * @returns XP3_ERR_OK, XP3_ERR_LIMIT past builder->max members or
 *          builder->maxBytes bytes, or XP3_ERR_NO_MEMORY; the builder
 *          stays usable after a failure
 */
xp3ErrCode
xp3ArrayBuilderAdd(xp3ArrayBuilder *builder, xp3Value *member,
                   xp3ArrayWork *work) {
    xp3ErrCode err;
    size_t bytes;
    size_t copied;

    work->steps++;
    err = makeRoom(builder, member, &bytes);
    if (err != XP3_ERR_OK) {
        xp3ValueUnref(member);
        return(err);
    }
    work->steps += xp3ValueDetachWork(member, &copied);
    work->bytes += copied;
    member = xp3ValueDetach(member);
    if (member == NULL)
        return(XP3_ERR_NO_MEMORY);
    builder->members[builder->count++] = member;
    builder->bytes += bytes;
    return(XP3_ERR_OK);
}

/**
 * Add a member of another array to an array being built. It holds no
 * constants already, so this adds a reference and a step, whatever
 * the size of the member.
 *
 * @param builder  the builder
 * @param array    the array
 * @param index    the 0-based index of the member
 * @param work     the work, to which this adds a step
 * @returns XP3_ERR_OK, XP3_ERR_LIMIT or XP3_ERR_NO_MEMORY, as
 *          xp3ArrayBuilderAdd() does
 */
xp3ErrCode
xp3ArrayBuilderAddMember(xp3ArrayBuilder *builder, const xp3Array *array,
                         size_t index, xp3ArrayWork *work) {
    xp3Value *member = array->members[index];
    xp3ErrCode err;
    size_t bytes;

    work->steps++;
    err = makeRoom(builder, member, &bytes);
    if (err != XP3_ERR_OK)
        return(err);
    builder->members[builder->count++] = xp3ValueRef(member);
    builder->bytes += bytes;
    return(XP3_ERR_OK);
}

/**
 * Turn the members collected into an array. The builder is empty
 * afterwards, also on failure.
 *
 * @param builder  the builder
 * @returns the array with one reference, or NULL if memory allocation
 *          failed
 */
xp3Array *
xp3ArrayBuilderFinish(xp3ArrayBuilder *builder) {
    xp3Array *array = xmlMalloc(sizeof(*array));

    if (array == NULL) {
        xp3ArrayBuilderClear(builder);
        return(NULL);
    }
    array->refs = 1;
    array->next = NULL;
    array->size = builder->count;
    array->bytes = builder->bytes;
    array->members = builder->members;
    if (builder->count == 0) {
        xmlFree(builder->members);
        array->members = NULL;
    }
    builder->members = NULL;
    builder->count = 0;
    builder->cap = 0;
    builder->bytes = 0;
    return(array);
}

/**
 * Abandon an array being built, releasing its members.
 *
 * @param builder  the builder
 */
void
xp3ArrayBuilderClear(xp3ArrayBuilder *builder) {
    xp3Pending pending = { NULL, NULL, NULL };
    size_t i;

    for (i = 0; i < builder->count; i++)
        xp3ValueDrop(builder->members[i], &pending);
    xp3PendingFree(&pending);
    xmlFree(builder->members);
    builder->members = NULL;
    builder->count = 0;
    builder->cap = 0;
    builder->bytes = 0;
}

/*
 * Arrays in the API (xpath3.h)
 */

/* The array at a position of a sequence, borrowed from it, or NULL if
 * there is no such item or it is not an array */
static const xp3Array *
sequenceArray(const xp3Sequence *seq, size_t index) {
    xp3Item item;

    if ((seq == NULL) || (index >= xp3ValueCount(seq)) ||
        (seq->shape == XP3_SEQ_RANGE) ||
        (xp3ValueItemAt(seq, index, &item) <= 0))
        return(NULL);
    /* The sequence holds the item */
    xp3ItemUnref(item);
    if (item.kind != XP3_ITEM_ARRAY)
        return(NULL);
    return(item.u.array);
}

/**
 * Get the number of members of an array, as array:size returns it
 * (F&O 3.1, 17.3.1).
 *
 * @param seq    the sequence
 * @param index  the 0-based position of the array
 * @param size   set to the number of members on success
 * @returns 0 on success, or -1 if the item is not an array, there is
 *          no such item, or size is NULL
 */
int
xp3SequenceArraySize(const xp3Sequence *seq, size_t index, size_t *size) {
    const xp3Array *array = sequenceArray(seq, index);

    if ((array == NULL) || (size == NULL))
        return(-1);
    *size = array->size;
    return(0);
}

/**
 * Get a member of an array, as array:get does (F&O 3.1, 17.3.2), but
 * by a 0-based position, like every other index of this API.
 *
 * @param seq       the sequence
 * @param index     the 0-based position of the array
 * @param position  the 0-based position of the member
 * @returns the member, which may be the empty sequence, to be freed
 *          with xp3FreeSequence(); NULL if the item is not an array,
 *          there is no such item or member
 */
xp3Sequence *
xp3SequenceArrayMember(const xp3Sequence *seq, size_t index,
                       size_t position) {
    const xp3Array *array = sequenceArray(seq, index);

    if ((array == NULL) || (position >= array->size))
        return(NULL);
    return(xp3ValueRef(array->members[position]));
}

/**
 * Create a sequence of one array from its members, as a square array
 * constructor would (XPath 3.1, 3.11.2.1). The arguments stay the
 * caller's: the array holds references to the members, or copies of
 * the parts that belong to a compiled expression, such as the
 * arguments of an extension function, so that it can outlive it.
 *
 * @param members  the members, any sequences; may be NULL if count is
 *                 0
 * @param count    the number of members
 * @param error    where to store the error, or NULL. It is set to NULL
 *                 on success, and must be freed with xp3ErrorFree()
 *                 otherwise.
 * @returns the sequence, to be freed with xp3FreeSequence(), or NULL if
 *          memory allocation failed. A NULL array or member, or more
 *          than 10 million members, return NULL without an error.
 */
xp3Sequence *
xp3NewArraySequence(xp3Sequence **members, size_t count, xp3Error **error) {
    xp3ArrayBuilder builder;
    xp3ArrayWork work = { 0, 0 };
    xp3Value *seq = NULL;
    xp3Array *array;
    size_t i;

    if (error != NULL)
        *error = NULL;
    if (((members == NULL) && (count > 0)) ||
        (count > XP3_MAX_SEQUENCE_ITEMS))
        return(NULL);
    for (i = 0; i < count; i++) {
        if (members[i] == NULL)
            return(NULL);
    }
    xp3ArrayBuilderInit(&builder, XP3_MAX_SEQUENCE_ITEMS, 0);
    for (i = 0; i < count; i++) {
        if (xp3ArrayBuilderAdd(&builder, xp3ValueRef(members[i]),
                               &work) != XP3_ERR_OK) {
            xp3ArrayBuilderClear(&builder);
            goto error;
        }
    }
    array = xp3ArrayBuilderFinish(&builder);
    if (array != NULL)
        seq = xp3ValueSingle(xp3ItemFromArray(array));
    if (seq != NULL)
        return(seq);

error:
    if (error != NULL)
        *error = xp3ErrorNoMemory();
    return(NULL);
}
