/*
 * xp3fnmap.c: the functions on maps
 *
 * Implementations of functions of F&O 3.1,
 * https://www.w3.org/TR/2017/REC-xpath-functions-31-20170321/, bound
 * to their signatures in xp3func.c: map:merge, map:size, map:keys,
 * map:contains, map:get, map:find, map:put, map:entry, map:remove and
 * map:for-each (17.1.2 to 17.1.11).
 *
 * The maps themselves are in xp3map.c. A function that makes a map
 * builds it with a map builder, from the map it changes if there is
 * one, so that the result shares what it doesn't change. Each
 * insertion, removal and lookup counts a step and the work of hashing
 * and comparing keys (D88).
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <stdint.h>
#include <string.h>

#include <libxml/xmlmemory.h>
#include <libxml/xmlstring.h>

#include "private/xp3array.h"
#include "private/xp3decimal.h"
#include "private/xp3error.h"
#include "private/xp3func.h"
#include "private/xp3funcitem.h"
#include "private/xp3map.h"
#include "private/xp3types.h"
#include "private/xp3value.h"

/* The map of an argument converted to map(*), borrowed from it */
static const xp3Map *
argMap(const xp3Value *value) {
    return(value->u.single.u.map);
}

/* The key of an argument converted to xs:anyAtomicType, borrowed from
 * it */
static xp3Atomic *
argKey(const xp3Value *value) {
    return(value->u.single.u.atomic);
}

/* A sequence of one map, from a builder, which is empty afterwards */
static xp3Value *
finishMap(xp3FuncCall *call, xp3MapBuilder *builder) {
    xp3Map *map = xp3MapBuilderFinish(builder);
    xp3Value *value;

    if (map == NULL) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(NULL);
    }
    value = xp3ValueSingle(xp3ItemFromMap(map));
    if (value == NULL)
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
    return(value);
}

/*
 * Put an entry into a map being built, as xp3MapBuilderPut() does,
 * counting its steps. Takes over the references to key and value.
 * Returns 0, or -1 after recording an error.
 */
static int
putEntry(xp3FuncCall *call, xp3MapBuilder *builder, xp3Atomic *key,
         xp3Value *value, xp3MapPutMode mode, int *found) {
    xp3MapWork work = { 0, 0 };
    xp3ErrCode err;

    err = xp3MapBuilderPut(builder, key, value, mode, found, &work);
    if (err != XP3_ERR_OK) {
        xp3FuncMapError(call, err);
        return(-1);
    }
    return(xp3FuncMapWork(call, &work));
}

/*
 * map:merge
 */

/* The values of the duplicates option of map:merge (F&O 3.1, 17.1.2) */
typedef enum {
    XP3_MERGE_USE_FIRST = 0,
    XP3_MERGE_USE_LAST,
    XP3_MERGE_USE_ANY,
    XP3_MERGE_REJECT,
    XP3_MERGE_COMBINE
} xp3MergeMode;

static const char *const xp3MergeModes[] = {
    "use-first", "use-last", "use-any", "reject", "combine"
};

/*
 * Read the duplicates option of map:merge from its options map, by
 * the option conventions (F&O 3.1, 1.5): the entry whose key is the
 * same key as "duplicates", if any, converted to xs:string by the
 * function conversion rules, which accept an untyped value or an
 * xs:anyURI and raise [err:XPTY0004] for anything else that isn't one
 * string, and then one of the values the function defines,
 * compared exactly [err:FOJS0005]. Other entries are ignored. Returns
 * 0, or -1 after recording an error.
 */
static int
mergeMode(xp3FuncCall *call, const xp3Map *options, xp3MergeMode *mode) {
    xp3MapWork work = { 0, 0 };
    xp3Atomic *name;
    xp3Value *value;
    const xmlChar *text;
    xp3Item item;
    size_t i;
    int found;

    *mode = XP3_MERGE_USE_FIRST;
    name = xp3AtomicNewString(XP3_TYPE_STRING, BAD_CAST "duplicates", 10);
    if (name == NULL) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    found = xp3MapGet(options, name, &value, &work);
    xp3AtomicUnref(name);
    if (found < 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    if (xp3FuncMapWork(call, &work) < 0) {
        xp3ValueUnref(value);
        return(-1);
    }
    if (found == 0)
        return(0);
    value = xp3FuncAtomize(call, value);
    if (value == NULL)
        return(-1);
    if (xp3ValueCount(value) != 1) {
        xp3FuncError(call, XP3_ERR_XPTY0004, "the duplicates option of "
                     "map:merge is not one xs:string");
        xp3ValueUnref(value);
        return(-1);
    }
    if (xp3ValueItemAt(value, 0, &item) <= 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        xp3ValueUnref(value);
        return(-1);
    }
    xp3ValueUnref(value);
    if (!xp3TypeDerivesFrom(item.u.atomic->type, XP3_TYPE_STRING) &&
        (item.u.atomic->type != XP3_TYPE_ANY_URI) &&
        (item.u.atomic->type != XP3_TYPE_UNTYPED_ATOMIC)) {
        xp3FuncError(call, XP3_ERR_XPTY0004, "the duplicates option of "
                     "map:merge is an xs:%s, not an xs:string",
                     (const char *) xp3TypeLocalName(item.u.atomic->type));
        xp3ItemUnref(item);
        return(-1);
    }
    text = item.u.atomic->u.str;
    for (i = 0; i < sizeof(xp3MergeModes) / sizeof(xp3MergeModes[0]);
         i++) {
        if (xmlStrEqual(text, BAD_CAST xp3MergeModes[i])) {
            *mode = (xp3MergeMode) i;
            xp3ItemUnref(item);
            return(0);
        }
    }
    xp3FuncError(call, XP3_ERR_FOJS0005, "the duplicates option of "
                 "map:merge is \"%.40s\", not use-first, use-last, use-any, "
                 "reject or combine", (const char *) text);
    xp3ItemUnref(item);
    return(-1);
}

/*
 * The values of keys that duplicates combine collects (17.1.2): for
 * each key found more than once, a sequence being built of all its
 * values, in order, and the last of its keys (D87). An index map from
 * the keys to the positions of their groups finds a group, so that
 * each value is appended once and never copied again.
 */
typedef struct {
    xp3Atomic *key;             /* one reference */
    xp3SeqBuilder values;
} xp3MergeGroup;

typedef struct {
    xp3MapBuilder index;        /* key: an xs:integer, the position */
    xp3MergeGroup *groups;
    size_t count;
    size_t cap;
} xp3Combine;

static void
combineClear(xp3Combine *combine) {
    size_t i;

    for (i = 0; i < combine->count; i++) {
        xp3AtomicUnref(combine->groups[i].key);
        xp3SeqBuilderClear(&combine->groups[i].values);
    }
    xmlFree(combine->groups);
    xp3MapBuilderClear(&combine->index);
}

/* Append the items of a value to a sequence being built. Returns 0, or
 * -1 after recording an error. */
static int
appendItems(xp3FuncCall *call, xp3SeqBuilder *builder,
            const xp3Value *value) {
    xp3Iter iter;
    xp3Item item;
    int found;

    if (xp3FuncSteps(call, xp3ValueCount(value)) < 0)
        return(-1);
    xp3IterInit(&iter, value);
    while ((found = xp3IterNext(&iter, &item)) > 0) {
        if (xp3FuncBuilderAdd(call, builder, item) < 0)
            return(-1);
    }
    if (found < 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    return(0);
}

/* A new group for a key, which starts with the value the result has
 * for it. Returns its position, or -1 after recording an error. */
static int64_t
combineNewGroup(xp3FuncCall *call, xp3Combine *combine,
                const xp3MapBuilder *result, xp3Atomic *key) {
    xp3MapWork work = { 0, 0 };
    xp3MergeGroup *group;
    xp3Atomic *position;
    xp3Value *positionValue;
    xp3Value *first;
    int found;

    if (combine->count >= combine->cap) {
        size_t cap = (combine->cap == 0) ? 8 : combine->cap * 2;
        xp3MergeGroup *groups;

        if (cap > SIZE_MAX / sizeof(xp3MergeGroup))
            groups = NULL;
        else
            groups = xmlRealloc(combine->groups,
                                cap * sizeof(xp3MergeGroup));
        if (groups == NULL) {
            xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
            return(-1);
        }
        combine->groups = groups;
        combine->cap = cap;
    }
    position = xp3AtomicNewInteger((int64_t) combine->count);
    if (position == NULL) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    positionValue = xp3ValueSingle(xp3ItemFromAtomic(position));
    if (positionValue == NULL) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    if (putEntry(call, &combine->index, xp3AtomicRef(key), positionValue,
                 XP3_MAP_KEEP, &found) < 0)
        return(-1);

    /* The key the group ends with is set by the caller */
    group = &combine->groups[combine->count];
    xp3FuncBuilderInit(call, &group->values);
    group->key = NULL;
    combine->count++;
    found = xp3MapBuilderGet(result, key, &first, &work);
    if (found < 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    if (xp3FuncMapWork(call, &work) < 0) {
        xp3ValueUnref(first);
        return(-1);
    }
    found = appendItems(call, &group->values, first);
    xp3ValueUnref(first);
    if (found < 0)
        return(-1);
    return((int64_t) combine->count - 1);
}

/*
 * Add the value of a key the result has already to its group, and
 * make the key the group's key. Takes over the reference to key.
 * Returns 0, or -1 after recording an error.
 */
static int
combineAdd(xp3FuncCall *call, xp3Combine *combine,
           const xp3MapBuilder *result, xp3Atomic *key,
           const xp3Value *value) {
    xp3MapWork work = { 0, 0 };
    xp3MergeGroup *group;
    xp3Value *index;
    int64_t position;
    int found;

    found = xp3MapBuilderGet(&combine->index, key, &index, &work);
    if (found < 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        xp3AtomicUnref(key);
        return(-1);
    }
    if (xp3FuncMapWork(call, &work) < 0) {
        xp3ValueUnref(index);
        xp3AtomicUnref(key);
        return(-1);
    }
    if (found > 0) {
        /* The positions are small integers */
        xp3DecimalToInt64(index->u.single.u.atomic->u.dec, &position);
        xp3ValueUnref(index);
    } else {
        position = combineNewGroup(call, combine, result, key);
        if (position < 0) {
            xp3AtomicUnref(key);
            return(-1);
        }
    }
    group = &combine->groups[position];
    xp3AtomicUnref(group->key);
    group->key = key;
    return(appendItems(call, &group->values, value));
}

/* Replace the value of each key of the groups by all its values, and
 * the key by the last one. Returns 0, or -1 after recording an
 * error. */
static int
combineFinish(xp3FuncCall *call, xp3Combine *combine,
              xp3MapBuilder *result) {
    size_t i;

    for (i = 0; i < combine->count; i++) {
        xp3MergeGroup *group = &combine->groups[i];
        xp3Value *values = xp3FuncBuilderFinish(call, &group->values);
        xp3Atomic *key = group->key;
        int found;

        group->key = NULL;
        if (values == NULL) {
            xp3AtomicUnref(key);
            return(-1);
        }
        if (putEntry(call, result, key, values, XP3_MAP_REPLACE,
                     &found) < 0)
            return(-1);
    }
    return(0);
}

/* Merge the entries of a map into the result, as the mode says.
 * Returns 0, or -1 after recording an error. */
static int
mergeMap(xp3FuncCall *call, xp3MapBuilder *result, const xp3Map *map,
         xp3MergeMode mode, xp3Combine *combine) {
    xp3MapPutMode put = XP3_MAP_KEEP;
    xp3MapIter iter;
    xp3Atomic *key;
    xp3Value *value;
    int found;

    if (mode == XP3_MERGE_USE_LAST)
        put = XP3_MAP_REPLACE;
    xp3MapIterInit(&iter, map);
    while (xp3MapIterNext(&iter, &key, &value) > 0) {
        if (putEntry(call, result, xp3AtomicRef(key), xp3ValueRef(value),
                     put, &found) < 0)
            return(-1);
        if (!found || (mode == XP3_MERGE_USE_FIRST) ||
            (mode == XP3_MERGE_USE_LAST) || (mode == XP3_MERGE_USE_ANY))
            continue;
        if (mode == XP3_MERGE_REJECT) {
            xp3FuncError(call, XP3_ERR_FOJS0003, "two maps given to "
                         "map:merge have the same key, and duplicates is "
                         "reject");
            return(-1);
        }
        if (combineAdd(call, combine, result, xp3AtomicRef(key),
                       value) < 0)
            return(-1);
    }
    return(0);
}

/**
 * map:merge#1 and map:merge#2 (F&O 3.1, 17.1.2): a map of the entries
 * of the maps given. A key in more than one map is handled as the
 * duplicates option says: use-first (the default) and use-any keep the
 * first key and value, use-last the last key and value, combine all
 * values in order with the last key (D87), and reject raises FOJS0003.
 * The option is checked also when there are no maps. The result starts
 * as the first map, so it shares its trie.
 *
 * @param call   the call
 * @param args   $maps (map(*)*) and $options (map(*))
 * @param count  1 or 2
 * @returns the map, or NULL on error
 */
xp3Value *
xp3FnMapMerge(xp3FuncCall *call, xp3Value **args, int count) {
    xp3MergeMode mode = XP3_MERGE_USE_FIRST;
    xp3MapBuilder result;
    xp3Combine combine;
    xp3Iter iter;
    xp3Item item;
    int started = 0;
    int found;

    if ((count > 1) && (mergeMode(call, argMap(args[1]), &mode) < 0))
        return(NULL);
    xp3FuncMapBuilderInit(call, &result);
    memset(&combine, 0, sizeof(combine));
    xp3FuncMapBuilderInit(call, &combine.index);
    xp3IterInit(&iter, args[0]);
    while ((found = xp3IterNext(&iter, &item)) > 0) {
        int ret = 0;

        /* Converted: maps only */
        if (!started)
            xp3MapBuilderStart(&result, item.u.map);
        else
            ret = mergeMap(call, &result, item.u.map, mode, &combine);
        started = 1;
        xp3ItemUnref(item);
        if (ret < 0)
            goto error;
    }
    if (found < 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        goto error;
    }
    if (combineFinish(call, &combine, &result) < 0)
        goto error;
    combineClear(&combine);
    return(finishMap(call, &result));

error:
    combineClear(&combine);
    xp3MapBuilderClear(&result);
    return(NULL);
}

/*
 * Reading maps
 */

/**
 * map:size#1 (F&O 3.1, 17.1.3): the number of entries.
 *
 * @param call   the call
 * @param args   $map (map(*))
 * @param count  1
 * @returns an xs:integer, or NULL on error
 */
xp3Value *
xp3FnMapSize(xp3FuncCall *call, xp3Value **args, int count) {
    (void) count;
    return(xp3FuncAtomic(call, xp3AtomicNewInteger(
        (int64_t) argMap(args[0])->size)));
}

/**
 * map:keys#1 (F&O 3.1, 17.1.4): the keys, in an order that depends on
 * their hashes, the same in every run and on every platform (D86).
 * Each key counts a step.
 *
 * @param call   the call
 * @param args   $map (map(*))
 * @param count  1
 * @returns the keys, or NULL on error
 */
xp3Value *
xp3FnMapKeys(xp3FuncCall *call, xp3Value **args, int count) {
    const xp3Map *map = argMap(args[0]);
    xp3SeqBuilder builder;
    xp3MapIter iter;
    xp3Atomic *key;
    xp3Value *value;

    (void) count;
    if (xp3FuncSteps(call, map->size) < 0)
        return(NULL);
    xp3FuncBuilderInit(call, &builder);
    xp3MapIterInit(&iter, map);
    while (xp3MapIterNext(&iter, &key, &value) > 0) {
        if (xp3FuncBuilderAdd(call, &builder,
                              xp3ItemFromAtomic(xp3AtomicRef(key))) < 0) {
            xp3SeqBuilderClear(&builder);
            return(NULL);
        }
    }
    return(xp3FuncBuilderFinish(call, &builder));
}

/* Look a key up, map:get, counting its steps. Sets *value to the value
 * with a reference, or to NULL. Returns 1 or 0, or -1 after recording
 * an error. */
static int
getEntry(xp3FuncCall *call, const xp3Map *map, const xp3Atomic *key,
         xp3Value **value) {
    xp3MapWork work = { 0, 0 };
    int found = xp3MapGet(map, key, value, &work);

    if (found < 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    if (xp3FuncMapWork(call, &work) < 0) {
        xp3ValueUnref(*value);
        *value = NULL;
        return(-1);
    }
    return(found);
}

/**
 * map:contains#2 (F&O 3.1, 17.1.5): whether the map has an entry whose
 * key is the same key (17.1.1) as $key.
 *
 * @param call   the call
 * @param args   $map (map(*)) and $key (xs:anyAtomicType)
 * @param count  2
 * @returns an xs:boolean, or NULL on error
 */
xp3Value *
xp3FnMapContains(xp3FuncCall *call, xp3Value **args, int count) {
    xp3Value *value;
    int found;

    (void) count;
    found = getEntry(call, argMap(args[0]), argKey(args[1]), &value);
    if (found < 0)
        return(NULL);
    xp3ValueUnref(value);
    return(xp3FuncAtomic(call, xp3AtomicNewBoolean(found)));
}

/**
 * map:get#2 (F&O 3.1, 17.1.6): the value of the entry whose key is the
 * same key as $key, or the empty sequence if there is none.
 *
 * @param call   the call
 * @param args   $map (map(*)) and $key (xs:anyAtomicType)
 * @param count  2
 * @returns the value, or NULL on error
 */
xp3Value *
xp3FnMapGet(xp3FuncCall *call, xp3Value **args, int count) {
    xp3Value *value;
    int found;

    (void) count;
    found = getEntry(call, argMap(args[0]), argKey(args[1]), &value);
    if (found < 0)
        return(NULL);
    if (found == 0)
        return(xp3ValueEmpty());
    return(value);
}

/*
 * map:find
 */

static int
findIn(xp3FuncCall *call, xp3ArrayBuilder *result, const xp3Value *value,
       const xp3Atomic *key);

/* Search the entries of a map, in the order of map:keys (D86, D91):
 * the value of an entry whose key is the same key goes into the
 * result, and then the value is searched, whatever its key. Each
 * entry counts a step and the bytes of the keys compared; the map
 * counts a level of the depth. Returns 0, or -1 after recording an
 * error. */
static int
findInMap(xp3FuncCall *call, xp3ArrayBuilder *result, const xp3Map *map,
          const xp3Atomic *key) {
    xp3MapIter iter;
    xp3Atomic *entryKey;
    xp3Value *value;
    int ret = 0;

    if (xp3FuncEnter(call) < 0)
        return(-1);
    xp3MapIterInit(&iter, map);
    while ((ret == 0) && (xp3MapIterNext(&iter, &entryKey, &value) > 0)) {
        xp3MapWork work = { 0, 0 };
        int same;

        work.bytes = (uint64_t) xp3AtomicSize(entryKey, SIZE_MAX) +
                     xp3AtomicSize(key, SIZE_MAX);
        same = xp3MapSameKey(entryKey, key);
        if (same < 0) {
            xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
            ret = -1;
        } else if (xp3FuncMapWork(call, &work) < 0) {
            ret = -1;
        } else if (same &&
                   (xp3FuncArrayAdd(call, result, xp3ValueRef(value)) < 0)) {
            ret = -1;
        } else {
            ret = findIn(call, result, value, key);
        }
    }
    xp3FuncLeave(call);
    return(ret);
}

/* Search the members of an array, in order. The array counts a level
 * of the depth. Returns 0, or -1 after recording an error. */
static int
findInArray(xp3FuncCall *call, xp3ArrayBuilder *result,
            const xp3Array *array, const xp3Atomic *key) {
    size_t i;
    int ret = 0;

    if (xp3FuncEnter(call) < 0)
        return(-1);
    for (i = 0; (ret == 0) && (i < array->size); i++)
        ret = findIn(call, result, array->members[i], key);
    xp3FuncLeave(call);
    return(ret);
}

/* Search the items of a value, in order, each counting a step: maps
 * and arrays in it, at any depth. A range holds integers only. Returns
 * 0, or -1 after recording an error. */
static int
findIn(xp3FuncCall *call, xp3ArrayBuilder *result, const xp3Value *value,
       const xp3Atomic *key) {
    xp3Iter iter;
    xp3Item item;
    int found;
    int ret = 0;

    if (value->shape == XP3_SEQ_RANGE)
        return(0);
    if (xp3FuncSteps(call, xp3ValueCount(value)) < 0)
        return(-1);
    xp3IterInit(&iter, value);
    while ((ret == 0) && ((found = xp3IterNext(&iter, &item)) != 0)) {
        if (found < 0) {
            xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
            return(-1);
        }
        if (item.kind == XP3_ITEM_MAP)
            ret = findInMap(call, result, item.u.map, key);
        else if (item.kind == XP3_ITEM_ARRAY)
            ret = findInArray(call, result, item.u.array, key);
        xp3ItemUnref(item);
    }
    return(ret);
}

/**
 * map:find#2 (F&O 3.1, 17.1.7): an array of the values of every entry
 * whose key is the same key as $key, in the maps of $input and in the
 * maps and arrays within them at any depth. The search goes through
 * sequences and the members of arrays in order, and through the
 * entries of a map in the order of map:keys (D86, D91): the value of
 * an entry whose key matches goes into the result before the value is
 * searched. The result is an array, empty if nothing matched.
 *
 * @param call   the call
 * @param args   $input (item()*) and $key (xs:anyAtomicType)
 * @param count  2
 * @returns the array, or NULL on error
 */
xp3Value *
xp3FnMapFind(xp3FuncCall *call, xp3Value **args, int count) {
    xp3ArrayBuilder result;

    (void) count;
    xp3FuncArrayBuilderInit(call, &result);
    if (findIn(call, &result, args[0], argKey(args[1])) < 0) {
        xp3ArrayBuilderClear(&result);
        return(NULL);
    }
    return(xp3FuncArrayFinish(call, &result));
}

/*
 * Making maps
 */

/**
 * map:put#3 (F&O 3.1, 17.1.8): the map with an entry for $key whose
 * value is $value. It replaces the entry of the same key, if any, key
 * and all, as the definition by map:remove and map:merge gives (D87).
 * The result shares the rest of the map.
 *
 * @param call   the call
 * @param args   $map (map(*)), $key (xs:anyAtomicType) and $value
 *               (item()*)
 * @param count  3
 * @returns the map, or NULL on error
 */
xp3Value *
xp3FnMapPut(xp3FuncCall *call, xp3Value **args, int count) {
    xp3MapBuilder builder;
    int found;

    (void) count;
    xp3FuncMapBuilderInit(call, &builder);
    xp3MapBuilderStart(&builder, argMap(args[0]));
    if (putEntry(call, &builder, xp3AtomicRef(argKey(args[1])),
                 xp3ValueRef(args[2]), XP3_MAP_REPLACE, &found) < 0) {
        xp3MapBuilderClear(&builder);
        return(NULL);
    }
    return(finishMap(call, &builder));
}

/**
 * map:entry#2 (F&O 3.1, 17.1.9): a map of one entry, as map{$key:
 * $value} makes it.
 *
 * @param call   the call
 * @param args   $key (xs:anyAtomicType) and $value (item()*)
 * @param count  2
 * @returns the map, or NULL on error
 */
xp3Value *
xp3FnMapEntry(xp3FuncCall *call, xp3Value **args, int count) {
    xp3MapBuilder builder;
    int found;

    (void) count;
    xp3FuncMapBuilderInit(call, &builder);
    if (putEntry(call, &builder, xp3AtomicRef(argKey(args[0])),
                 xp3ValueRef(args[1]), XP3_MAP_KEEP, &found) < 0) {
        xp3MapBuilderClear(&builder);
        return(NULL);
    }
    return(finishMap(call, &builder));
}

/**
 * map:remove#2 (F&O 3.1, 17.1.10): the map without the entries of the
 * keys in $keys; keys it doesn't have are ignored. The result shares
 * the rest of the map.
 *
 * @param call   the call
 * @param args   $map (map(*)) and $keys (xs:anyAtomicType*)
 * @param count  2
 * @returns the map, or NULL on error
 */
xp3Value *
xp3FnMapRemove(xp3FuncCall *call, xp3Value **args, int count) {
    xp3MapBuilder builder;
    xp3Iter iter;
    xp3Item key;
    int found;

    (void) count;
    xp3FuncMapBuilderInit(call, &builder);
    xp3MapBuilderStart(&builder, argMap(args[0]));
    xp3IterInit(&iter, args[1]);
    while ((found = xp3IterNext(&iter, &key)) > 0) {
        xp3MapWork work = { 0, 0 };
        xp3ErrCode err;

        err = xp3MapBuilderRemove(&builder, key.u.atomic, &work);
        xp3ItemUnref(key);
        if (err != XP3_ERR_OK) {
            xp3FuncMapError(call, err);
            goto error;
        }
        if (xp3FuncMapWork(call, &work) < 0)
            goto error;
    }
    if (found < 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        goto error;
    }
    return(finishMap(call, &builder));

error:
    xp3MapBuilderClear(&builder);
    return(NULL);
}

/*
 * map:for-each
 */

/* Call the action of map:for-each on an entry. Returns its value, or
 * NULL after recording an error. */
static xp3Value *
callWithEntry(xp3FuncCall *call, xp3FuncItem *func, xp3Atomic *key,
              xp3Value *value) {
    xp3Value *args[2];

    args[0] = xp3ValueSingle(xp3ItemFromAtomic(xp3AtomicRef(key)));
    if (args[0] == NULL) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(NULL);
    }
    args[1] = xp3ValueRef(value);
    return(xp3FuncCallItem(call, func, args, 2));
}

/**
 * map:for-each#2 (F&O 3.1, 17.1.11): the values of $action called on
 * each key and its value, in the order of map:keys, concatenated. The
 * arity of $action is checked before the first call, also for an
 * empty map (D80).
 *
 * @param call   the call
 * @param args   $map (map(*)) and $action (function(xs:anyAtomicType,
 *               item()*) as item()*)
 * @param count  2
 * @returns the values, or NULL on error
 */
xp3Value *
xp3FnMapForEach(xp3FuncCall *call, xp3Value **args, int count) {
    xp3FuncItem *func;
    xp3SeqBuilder builder;
    xp3MapIter iter;
    xp3Atomic *key;
    xp3Value *value;

    (void) count;
    func = xp3FuncFunctionArg(call, args[1], 2, 2,
                              "function(xs:anyAtomicType, item()*) as "
                              "item()*");
    if (func == NULL)
        return(NULL);
    xp3FuncBuilderInit(call, &builder);
    xp3MapIterInit(&iter, argMap(args[0]));
    while (xp3MapIterNext(&iter, &key, &value) > 0) {
        xp3Value *result = callWithEntry(call, func, key, value);
        int ret;

        if (result == NULL)
            goto error;
        ret = appendItems(call, &builder, result);
        xp3ValueUnref(result);
        if (ret < 0)
            goto error;
    }
    xp3FuncItemUnref(func);
    return(xp3FuncBuilderFinish(call, &builder));

error:
    xp3FuncItemUnref(func);
    xp3SeqBuilderClear(&builder);
    return(NULL);
}
