/*
 * testmap.c: tests for maps, the hash array mapped trie of xp3map.c
 *
 * The tests only use the trie through xp3map.h. Keys that share some
 * or all bits of their hash are found with xp3MapHash(), so that the
 * shapes the tests need (a full node, a split, a node of keys with
 * equal hashes) follow the hash if it changes.
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <libxml/parser.h>
#include <libxml/xmlmemory.h>

#include "private/xp3decimal.h"
#include "private/xp3double.h"
#include "private/xp3map.h"
#include "private/xp3types.h"
#include "private/xp3value.h"
#include "testalloc.h"
#include "testtap.h"

static void
check(int cond, const char *what) {
    xp3TestCheck(cond, what);
}

/*
 * Keys and values
 */

static xp3Atomic *
stringKey(xp3TypeId type, const char *str) {
    return(xp3AtomicNewString(type, BAD_CAST str, strlen(str)));
}

static xp3Atomic *
decimalKey(const char *digits) {
    xp3Decimal *dec = NULL;

    if (xp3DecimalParse(BAD_CAST digits, strlen(digits), 0, &dec) !=
        XP3_ERR_OK)
        return(NULL);
    return(xp3AtomicNewDecimal(XP3_TYPE_DECIMAL, dec));
}

/* The low bits of the hash of a key, or -1 if it can't be hashed */
static int64_t
hashOf(const xp3Atomic *key) {
    uint32_t hash;

    if ((key == NULL) || (xp3MapHash(key, &hash) < 0))
        return(-1);
    return((int64_t) hash);
}

/* Put a key with the integer n as its value; takes over the key */
static xp3ErrCode
put(xp3MapBuilder *builder, xp3Atomic *key, int64_t n, xp3MapPutMode mode,
    int *found) {
    xp3MapWork work = { 0, 0 };
    xp3Value *value = NULL;

    if ((key == NULL) || (xp3ValueRange(n, n, &value) != XP3_ERR_OK)) {
        xp3AtomicUnref(key);
        return(XP3_ERR_NO_MEMORY);
    }
    return(xp3MapBuilderPut(builder, key, value, mode, found, &work));
}

/* The integer value of a key: -1 if the map doesn't have it, -2 on
 * failure. The map or the builder is looked in, whichever isn't NULL. */
static int64_t
valueOf(const xp3Map *map, const xp3MapBuilder *builder,
        const xp3Atomic *key) {
    xp3MapWork work = { 0, 0 };
    xp3Value *value = NULL;
    int64_t n = -2;
    int found;

    if (map != NULL)
        found = xp3MapGet(map, key, &value, &work);
    else
        found = xp3MapBuilderGet(builder, key, &value, &work);
    if (found == 0)
        return(-1);
    if ((found > 0) && (value->shape == XP3_SEQ_RANGE))
        n = value->u.range.first;
    xp3ValueUnref(value);
    return(n);
}

/* The entries an iterator visits, checked against size */
static size_t
countEntries(const xp3Map *map) {
    xp3MapIter iter;
    xp3Atomic *key;
    xp3Value *value;
    size_t count = 0;

    xp3MapIterInit(&iter, map);
    while (xp3MapIterNext(&iter, &key, &value) > 0)
        count++;
    return(count);
}

/*
 * op:same-key and the hash
 */

/* Two keys: whether they are the same key, and that the same keys
 * hash equal */
static void
checkSameKey(xp3Atomic *key1, xp3Atomic *key2, int same, const char *what) {
    int64_t hash1 = hashOf(key1);
    int64_t hash2 = hashOf(key2);

    check((key1 != NULL) && (key2 != NULL) &&
          (xp3MapSameKey(key1, key2) == same) &&
          (xp3MapSameKey(key2, key1) == same) &&
          (hash1 >= 0) && (hash2 >= 0) && (!same || (hash1 == hash2)),
          what);
    xp3AtomicUnref(key1);
    xp3AtomicUnref(key2);
}

static void
testSameKey(void) {
    checkSameKey(xp3AtomicNewInteger(1), xp3AtomicNewDouble(1.0), 1,
                 "1 and 1.0e0");
    checkSameKey(xp3AtomicNewInteger(1), xp3AtomicNewFloat(1.0f), 1,
                 "1 and xs:float('1')");
    checkSameKey(decimalKey("1.0"), xp3AtomicNewInteger(1), 1,
                 "1.0 and 1");
    checkSameKey(decimalKey("0.5"), xp3AtomicNewDouble(0.5), 1,
                 "0.5 and 0.5e0");
    checkSameKey(decimalKey("0.1"), xp3AtomicNewDouble(0.1), 0,
                 "0.1 and 0.1e0");
    checkSameKey(decimalKey("0.1000000000000000055511151231257827021181583"
                            "404541015625"),
                 xp3AtomicNewDouble(0.1), 1,
                 "the exact value of 0.1e0 and 0.1e0");
    checkSameKey(decimalKey("100000000000000000000"),
                 xp3AtomicNewDouble(1e20), 1,
                 "an integer past 64 bits and its double");
    checkSameKey(decimalKey("9007199254740993"),
                 xp3AtomicNewDouble(9007199254740992.0), 0,
                 "an integer a double can't hold");
    checkSameKey(xp3AtomicNewFloat(0.1f), xp3AtomicNewDouble(0.1), 0,
                 "0.1 as a float and as a double");
    checkSameKey(xp3AtomicNewFloat(1.5f), decimalKey("1.5"), 1,
                 "a float and a decimal");
    checkSameKey(xp3AtomicNewDouble(-0.0), xp3AtomicNewInteger(0), 1,
                 "-0 and 0");
    checkSameKey(xp3AtomicNewFloat(-0.0f), xp3AtomicNewDouble(0.0), 1,
                 "a float -0 and 0e0");
    checkSameKey(xp3AtomicNewDouble(xp3DoubleNaN()),
                 xp3AtomicNewFloat((float) xp3DoubleNaN()), 1,
                 "NaN and NaN");
    checkSameKey(xp3AtomicNewDouble(INFINITY), xp3AtomicNewFloat(INFINITY),
                 1, "INF and INF");
    checkSameKey(xp3AtomicNewDouble(INFINITY), xp3AtomicNewDouble(-INFINITY),
                 0, "INF and -INF");
    checkSameKey(stringKey(XP3_TYPE_STRING, "a"),
                 stringKey(XP3_TYPE_ANY_URI, "a"), 1, "a string and a URI");
    checkSameKey(stringKey(XP3_TYPE_UNTYPED_ATOMIC, "a"),
                 stringKey(XP3_TYPE_NCNAME, "a"), 1,
                 "untypedAtomic and NCName");
    checkSameKey(stringKey(XP3_TYPE_STRING, "1"), xp3AtomicNewInteger(1),
                 0, "a string and a number");
    checkSameKey(xp3AtomicNewBoolean(1), xp3AtomicNewInteger(1), 0,
                 "a boolean and a number");
    checkSameKey(xp3AtomicNewBinary(XP3_TYPE_HEX_BINARY,
                                    (const unsigned char *) "A", 1),
                 xp3AtomicNewBinary(XP3_TYPE_BASE64_BINARY,
                                    (const unsigned char *) "A", 1),
                 0, "hexBinary and base64Binary");
    checkSameKey(xp3AtomicNewQName(BAD_CAST "urn:x", BAD_CAST "a",
                                   BAD_CAST "b"),
                 xp3AtomicNewQName(BAD_CAST "urn:x", BAD_CAST "c",
                                   BAD_CAST "b"),
                 1, "QNames with other prefixes");
}

/*
 * Many keys, sharing and removal
 */

static void
testManyKeys(void) {
    const int64_t count = 100000;
    xp3MapBuilder builder;
    xp3Map *map = NULL;
    xp3Map *changed = NULL;
    xp3Atomic *key;
    int64_t i;
    int found;
    int good = 1;

    xp3MapBuilderInit(&builder, XP3_MAX_SEQUENCE_ITEMS, 0);
    for (i = 0; (i < count) && good; i++)
        good = (put(&builder, xp3AtomicNewInteger(i), i, XP3_MAP_KEEP,
                    &found) == XP3_ERR_OK) && !found;
    check(good && (builder.size == (size_t) count), "keys put");
    map = xp3MapBuilderFinish(&builder);
    if (map == NULL) {
        check(0, "a map of many keys");
        return;
    }
    check(countEntries(map) == (size_t) count, "every entry iterated");
    for (i = 0; (i < count) && good; i++) {
        key = xp3AtomicNewDouble((double) i);
        good = (valueOf(map, NULL, key) == i);
        xp3AtomicUnref(key);
    }
    check(good, "every key found, as a double");
    key = xp3AtomicNewInteger(count);
    check(valueOf(map, NULL, key) == -1, "an absent key");
    xp3AtomicUnref(key);

    /* A builder started from the map copies only the paths it changes */
    xp3MapBuilderInit(&builder, XP3_MAX_SEQUENCE_ITEMS, 0);
    xp3MapBuilderStart(&builder, map);
    for (i = 0; (i < count) && good; i += 10)
        good = (put(&builder, xp3AtomicNewInteger(i), -i - 10,
                    XP3_MAP_REPLACE, &found) == XP3_ERR_OK) && found;
    for (i = 1; (i < count) && good; i += 10) {
        xp3MapWork work = { 0, 0 };

        key = xp3AtomicNewInteger(i);
        good = (key != NULL) &&
               (xp3MapBuilderRemove(&builder, key, &work) == XP3_ERR_OK);
        xp3AtomicUnref(key);
    }
    check(good && (builder.size == (size_t) (count - count / 10)),
          "keys replaced and removed");
    changed = xp3MapBuilderFinish(&builder);
    check((changed != NULL) && (countEntries(changed) == changed->size),
          "the changed map");
    for (i = 0; (i < 20) && (changed != NULL); i++) {
        int64_t expected = i;

        if (i % 10 == 0)
            expected = -i - 10;
        else if (i % 10 == 1)
            expected = -1;
        key = xp3AtomicNewInteger(i);
        good = good && (valueOf(changed, NULL, key) == expected) &&
               (valueOf(map, NULL, key) == i);
        xp3AtomicUnref(key);
    }
    check(good && (map->size == (size_t) count) &&
          (countEntries(map) == (size_t) count),
          "the changed map shares with the first, which stays the same");
    xp3MapUnref(changed);

    /* Removing every key leaves an empty map */
    xp3MapBuilderInit(&builder, XP3_MAX_SEQUENCE_ITEMS, 0);
    xp3MapBuilderStart(&builder, map);
    for (i = count - 1; (i >= 0) && good; i--) {
        xp3MapWork work = { 0, 0 };

        key = xp3AtomicNewInteger(i);
        good = (key != NULL) &&
               (xp3MapBuilderRemove(&builder, key, &work) == XP3_ERR_OK);
        xp3AtomicUnref(key);
    }
    check(good && (builder.size == 0) && (builder.root == NULL),
          "every key removed");
    xp3MapBuilderClear(&builder);
    xp3MapUnref(map);
}

/* Keep the first, or replace the key and the value */
static void
testPutModes(void) {
    xp3MapBuilder builder;
    xp3MapIter iter;
    xp3Atomic *key;
    xp3Atomic *replaced = NULL;
    xp3Value *value;
    xp3Map *map;
    int found1 = 0;
    int found2 = 0;
    int found3 = 0;

    xp3MapBuilderInit(&builder, 2, 0);
    check((put(&builder, xp3AtomicNewInteger(1), 1, XP3_MAP_KEEP,
               &found1) == XP3_ERR_OK) &&
          (put(&builder, xp3AtomicNewDouble(1.0), 2, XP3_MAP_KEEP,
               &found2) == XP3_ERR_OK) &&
          !found1 && found2 && (builder.size == 1),
          "a same key is kept");
    check((put(&builder, decimalKey("1.0"), 3, XP3_MAP_REPLACE,
               &found3) == XP3_ERR_OK) && found3 && (builder.size == 1),
          "or replaced");
    check((put(&builder, xp3AtomicNewInteger(2), 4, XP3_MAP_KEEP,
               &found1) == XP3_ERR_OK) &&
          (put(&builder, xp3AtomicNewInteger(3), 5, XP3_MAP_KEEP,
               &found2) == XP3_ERR_LIMIT) &&
          (put(&builder, xp3AtomicNewInteger(2), 6, XP3_MAP_REPLACE,
               &found3) == XP3_ERR_OK) && found3 && (builder.size == 2),
          "past the most entries, only keys already there");
    map = xp3MapBuilderFinish(&builder);
    if (map == NULL) {
        check(0, "a map of two keys");
        return;
    }
    /* The entry of value 3 has the decimal key it was put with */
    xp3MapIterInit(&iter, map);
    while (xp3MapIterNext(&iter, &key, &value) > 0) {
        if ((value->shape == XP3_SEQ_RANGE) && (value->u.range.first == 3))
            replaced = key;
    }
    check((replaced != NULL) && (replaced->type == XP3_TYPE_DECIMAL),
          "the key is replaced too");
    xp3MapUnref(map);
}

/*
 * Keys with equal hashes
 */

typedef struct {
    uint32_t hash;
    uint32_t index;
} xp3HashedKey;

static int
compareHashed(const void *a, const void *b) {
    const xp3HashedKey *x = a;
    const xp3HashedKey *y = b;

    if (x->hash != y->hash)
        return((x->hash < y->hash) ? -1 : 1);
    return((x->index < y->index) ? -1 : (x->index > y->index));
}

static xp3Atomic *
numberedKey(uint32_t index) {
    char name[32];

    snprintf(name, sizeof(name), "k%lu", (unsigned long) index);
    return(stringKey(XP3_TYPE_STRING, name));
}

/*
 * Find pairs of string keys with equal 32-bit hashes, by the birthday
 * paradox: among 400,000 keys about 18 pairs are expected. Fills pairs
 * with the indexes of up to max pairs, and returns their number.
 */
static size_t
findCollisions(uint32_t (*pairs)[2], size_t max) {
    const uint32_t count = 400000;
    xp3HashedKey *keys = xmlMalloc(count * sizeof(*keys));
    size_t found = 0;
    uint32_t i;

    if (keys == NULL)
        return(0);
    for (i = 0; i < count; i++) {
        xp3Atomic *key = numberedKey(i);
        int64_t hash = hashOf(key);

        xp3AtomicUnref(key);
        if (hash < 0) {
            xmlFree(keys);
            return(0);
        }
        keys[i].hash = (uint32_t) hash;
        keys[i].index = i;
    }
    qsort(keys, count, sizeof(*keys), compareHashed);
    for (i = 1; (i < count) && (found < max); i++) {
        if (keys[i].hash == keys[i - 1].hash) {
            pairs[found][0] = keys[i - 1].index;
            pairs[found][1] = keys[i].index;
            found++;
        }
    }
    xmlFree(keys);
    return(found);
}

/* The pairs testCollisions() found, for testAllocationFailures() */
static uint32_t xp3Pairs[4][2];
static size_t xp3PairCount;

static void
testCollisions(void) {
    xp3MapBuilder builder;
    xp3Map *map;
    xp3Map *smaller = NULL;
    xp3Atomic *key;
    size_t i;
    int found;
    int good = 1;

    xp3PairCount = findCollisions(xp3Pairs, 4);
    if (xp3PairCount < 2) {
        check(0, "keys with equal hashes found");
        return;
    }
    xp3MapBuilderInit(&builder, XP3_MAX_SEQUENCE_ITEMS, 0);
    for (i = 0; (i < xp3PairCount) && good; i++) {
        good = (put(&builder, numberedKey(xp3Pairs[i][0]), 2 * i,
                    XP3_MAP_KEEP, &found) == XP3_ERR_OK) && !found &&
               (put(&builder, numberedKey(xp3Pairs[i][1]), 2 * i + 1,
                    XP3_MAP_KEEP, &found) == XP3_ERR_OK) && !found;
    }
    /* Replacing in a node of equal hashes */
    good = good && (put(&builder, numberedKey(xp3Pairs[0][1]), 100,
                        XP3_MAP_REPLACE, &found) == XP3_ERR_OK) && found;
    check(good && (builder.size == 2 * xp3PairCount),
          "keys with equal hashes put");
    map = xp3MapBuilderFinish(&builder);
    if (map == NULL) {
        check(0, "a map of keys with equal hashes");
        return;
    }
    check(countEntries(map) == map->size, "every entry iterated");
    for (i = 0; (i < xp3PairCount) && good; i++) {
        int64_t second = 2 * i + 1;

        if (i == 0)
            second = 100;
        key = numberedKey(xp3Pairs[i][0]);
        good = (valueOf(map, NULL, key) == (int64_t) (2 * i));
        xp3AtomicUnref(key);
        key = numberedKey(xp3Pairs[i][1]);
        good = good && (valueOf(map, NULL, key) == second);
        xp3AtomicUnref(key);
    }
    check(good, "each key of equal hashes found");

    /* Removing one of two keys with equal hashes */
    xp3MapBuilderInit(&builder, XP3_MAX_SEQUENCE_ITEMS, 0);
    xp3MapBuilderStart(&builder, map);
    key = numberedKey(xp3Pairs[0][0]);
    if (key != NULL) {
        xp3MapWork work = { 0, 0 };

        good = (xp3MapBuilderRemove(&builder, key, &work) == XP3_ERR_OK) &&
               (work.steps > 0);
        smaller = xp3MapBuilderFinish(&builder);
        good = good && (smaller != NULL) &&
               (valueOf(smaller, NULL, key) == -1) &&
               (valueOf(map, NULL, key) == 0);
        xp3AtomicUnref(key);
    }
    key = numberedKey(xp3Pairs[0][1]);
    check(good && (smaller != NULL) && (valueOf(smaller, NULL, key) == 100) &&
          (smaller->size == map->size - 1) &&
          (countEntries(smaller) == smaller->size),
          "one of two keys with equal hashes removed");
    xp3AtomicUnref(key);
    xp3MapBuilderClear(&builder);
    xp3MapUnref(smaller);
    xp3MapUnref(map);
}

/*
 * Allocation failures: the builder stays usable after a failed put or
 * removal, with the entries it had, and a map it shares nodes with
 * doesn't change
 */

/* Keys whose hashes differ in their low 5 bits, for a node with a
 * slot of each: up to 32, found among the integers */
static size_t
fullNodeKeys(int64_t *keys, size_t max) {
    unsigned long used = 0;
    size_t count = 0;
    int64_t i;

    for (i = 0; (i < 100000) && (count < max); i++) {
        xp3Atomic *key = xp3AtomicNewInteger(i);
        int64_t hash = hashOf(key);

        xp3AtomicUnref(key);
        if ((hash >= 0) && !(used & (1UL << (hash & 31)))) {
            used |= 1UL << (hash & 31);
            keys[count++] = i;
        }
    }
    return(count);
}

/* An integer key whose hash shares its low 10 bits with that of
 * another, so that inserting it splits a slot two levels down */
static int64_t
splittingKey(int64_t other) {
    xp3Atomic *key = xp3AtomicNewInteger(other);
    int64_t want = hashOf(key);
    int64_t i;

    xp3AtomicUnref(key);
    for (i = other + 1; (want >= 0) && (i < other + 10000000); i++) {
        int64_t hash;

        key = xp3AtomicNewInteger(i);
        hash = hashOf(key);
        xp3AtomicUnref(key);
        if ((hash >= 0) && ((hash & 1023) == (want & 1023)))
            return(i);
    }
    return(-1);
}

/* The keys of a map being built, each with its position as value */
typedef struct {
    xp3Atomic *keys[40];
    size_t count;
} xp3KeySet;

static int
buildFrom(xp3MapBuilder *builder, const xp3KeySet *set) {
    size_t i;
    int found;

    xp3MapBuilderInit(builder, XP3_MAX_SEQUENCE_ITEMS, 0);
    for (i = 0; i < set->count; i++) {
        if (put(builder, xp3AtomicRef(set->keys[i]), (int64_t) i,
                XP3_MAP_KEEP, &found) != XP3_ERR_OK)
            return(0);
    }
    return(1);
}

/* Whether a map or builder has the keys of set from first on, each
 * with its position as value, and extra with the value 999 if
 * hasExtra, or not at all */
static int
hasEntries(const xp3Map *map, const xp3MapBuilder *builder,
           const xp3KeySet *set, size_t first, const xp3Atomic *extra,
           int hasExtra) {
    size_t i;
    int64_t expected = -1;

    for (i = first; i < set->count; i++) {
        if (valueOf(map, builder, set->keys[i]) != (int64_t) i)
            return(0);
    }
    if (hasExtra)
        expected = 999;
    return((extra == NULL) || (valueOf(map, builder, extra) == expected));
}

/*
 * Put extra into a map built from set, or remove the first key of set
 * if extra is NULL, with each allocation failing in turn. If share,
 * the builder starts from a map of set, whose nodes it must copy.
 * Whether the change allocates at all is checked too: a removal in
 * place doesn't.
 */
static void
checkChangeFailures(const xp3KeySet *set, xp3Atomic *extra, int share,
                    int allocates, const char *what) {
    xp3MapBuilder builder;
    xp3Map *map = NULL;
    int i;

    if (share) {
        if (buildFrom(&builder, set))
            map = xp3MapBuilderFinish(&builder);
        xp3MapBuilderClear(&builder);
        if (map == NULL) {
            check(0, what);
            return;
        }
    }
    for (i = 0; i < 1000; i++) {
        xp3MapWork work = { 0, 0 };
        xp3ErrCode err;
        int injected;
        int found = 0;
        int good;

        if (share) {
            xp3MapBuilderInit(&builder, XP3_MAX_SEQUENCE_ITEMS, 0);
            xp3MapBuilderStart(&builder, map);
        } else if (!buildFrom(&builder, set)) {
            check(0, what);
            xp3MapBuilderClear(&builder);
            break;
        }
        xp3TestAllocFailAt(i);
        if (extra != NULL)
            err = put(&builder, xp3AtomicRef(extra), 999, XP3_MAP_KEEP,
                      &found);
        else
            err = xp3MapBuilderRemove(&builder, set->keys[0], &work);
        injected = xp3TestAllocFailed();
        xp3TestAllocFailAt(-1);

        if (err == XP3_ERR_OK) {
            size_t size = set->count + 1;

            if (extra == NULL)
                size = set->count - 1;
            good = (builder.size == size) &&
                   hasEntries(NULL, &builder, set, (extra == NULL), extra,
                              1);
        } else {
            /* The builder is as it was */
            good = injected && (err == XP3_ERR_NO_MEMORY) &&
                   (builder.size == set->count) &&
                   hasEntries(NULL, &builder, set, 0, extra, 0);
        }
        if (map != NULL)
            good = good && (map->size == set->count) &&
                   hasEntries(map, NULL, set, 0, extra, 0);
        xp3MapBuilderClear(&builder);
        if (!good) {
            xp3TestFail("%s, allocation %d", what, i);
            break;
        }
        if (!injected)
            break;
    }
    check((i < 1000) && ((i > 0) == allocates), what);
    xp3MapUnref(map);
}

static void
testAllocationFailures(void) {
    int64_t numbers[33];
    xp3KeySet set;
    xp3Atomic *extra = NULL;
    size_t count;
    size_t i;
    int64_t split;

    memset(&set, 0, sizeof(set));
    count = fullNodeKeys(numbers, 32);
    split = splittingKey(numbers[0]);
    if (!xp3TestAllocInstall()) {
        xp3TestSkip("this libxml2 ignores xmlMemSetup()");
        xp3TestAllocRestore();
        return;
    }
    if ((count != 32) || (split < 0)) {
        check(0, "keys for the allocation failures found");
        goto done;
    }
    /* Inserting the last slot of a node, built in place and shared */
    for (i = 0; i < 31; i++)
        set.keys[set.count++] = xp3AtomicNewInteger(numbers[i]);
    extra = xp3AtomicNewInteger(numbers[31]);
    checkChangeFailures(&set, extra, 0, 1, "inserting into a node in place");
    checkChangeFailures(&set, extra, 1, 1, "inserting into a shared node");
    checkChangeFailures(&set, NULL, 0, 0, "removing from a node in place");
    checkChangeFailures(&set, NULL, 1, 1, "removing from a shared node");
    xp3AtomicUnref(extra);

    /* Splitting a slot into nodes, below a shared node */
    extra = xp3AtomicNewInteger(split);
    checkChangeFailures(&set, extra, 0, 1, "splitting a slot in place");
    checkChangeFailures(&set, extra, 1, 1, "splitting a shared slot");
    xp3AtomicUnref(extra);
    extra = NULL;

    /* Keys with equal hashes, which need a node of their own */
    if (xp3PairCount >= 2) {
        set.keys[set.count++] = numberedKey(xp3Pairs[0][0]);
        set.keys[set.count++] = numberedKey(xp3Pairs[1][0]);
        set.keys[set.count++] = numberedKey(xp3Pairs[1][1]);
        extra = numberedKey(xp3Pairs[0][1]);
        checkChangeFailures(&set, extra, 0, 1, "keys with equal hashes");
        checkChangeFailures(&set, extra, 1, 1,
                            "keys with equal hashes, shared");
        xp3AtomicUnref(extra);
        /* Removing from a node of equal hashes: the removal takes the
         * first key of the set */
        extra = set.keys[0];
        set.keys[0] = set.keys[set.count - 1];
        set.keys[set.count - 1] = extra;
        extra = NULL;
        checkChangeFailures(&set, NULL, 0, 0,
                            "removing a key with an equal hash in place");
        checkChangeFailures(&set, NULL, 1, 1,
                            "removing a shared key with an equal hash");
    } else {
        check(0, "keys with equal hashes for the allocation failures");
    }

done:
    xp3TestAllocRestore();
    for (i = 0; i < set.count; i++)
        xp3AtomicUnref(set.keys[i]);
}

int
main(void) {
    xmlInitParser();

    XP3_TEST_RUN(testSameKey);
    XP3_TEST_RUN(testManyKeys);
    XP3_TEST_RUN(testPutModes);
    XP3_TEST_RUN(testCollisions);
    XP3_TEST_RUN(testAllocationFailures);

    return(xp3TestDone());
}
