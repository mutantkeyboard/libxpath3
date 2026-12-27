/*
 * xp3map.c: maps
 *
 * The map value of XDM 3.1, 2.8.2: a hash array mapped trie (HAMT) of
 * entries, keyed by op:same-key (F&O 3.1, 17.1.1). Maps are immutable
 * and share structure: a changed map copies the nodes on the path to
 * the entry it changes and shares the rest. A map being built belongs
 * to one builder, which changes the nodes it owns in place, so building
 * a map of n entries copies nothing (doc/DESIGN.md 4.1, D66, D86).
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <libxml/xmlmemory.h>
#include <libxml/xmlstring.h>

#include "private/xp3decimal.h"
#include "private/xp3error.h"
#include "private/xp3map.h"
#include "private/xp3types.h"
#include "private/xp3value.h"

/*
 * The trie
 *
 * Each level of the trie takes 5 bits of the 32-bit hash of a key, the
 * lowest first, so a node has at most 32 slots. A slot holds an entry
 * or a node one level down; the bitmap of a node says which of the 32
 * slots it has, and the slots are stored in bit order. Levels 0 to 6
 * take bits 0 to 31 (the last one only 2 bits). Keys whose hashes are
 * equal end up in a collision node at level 7, a plain list of entries
 * in insertion order. So a path has at most XP3_MAP_DEPTH nodes, and
 * the functions that walk one may recurse.
 *
 * The order of the entries, which map:keys gives, is the order of a
 * walk of the trie in slot order: it depends on the hashes alone, and
 * within a collision node on the order of insertion.
 */

#define XP3_MAP_BITS 5
#define XP3_MAP_HASH_BITS 32

typedef struct {
    uint32_t hash;              /* of the key, or of the keys below */
    xp3MapNode *child;          /* a node one level down, which this
                                 * slot holds a reference to, or NULL
                                 * for an entry */
    xp3Atomic *key;             /* of an entry: one reference each */
    xp3Value *value;
} xp3MapSlot;

struct _xp3MapNode {
    int refs;                   /* the maps, builders and nodes that
                                 * hold it */
    unsigned int count;         /* slots */
    uint32_t bitmap;            /* which slots there are; 0 for a
                                 * collision node */
    xp3MapSlot slots[];
};

/* Whether the node at a shift of the hash is a collision node */
static int
isCollision(unsigned int shift) {
    return(shift >= XP3_MAP_HASH_BITS);
}

/* The number of bits set */
static unsigned int
bitCount(uint32_t bits) {
    bits = bits - ((bits >> 1) & 0x55555555u);
    bits = (bits & 0x33333333u) + ((bits >> 2) & 0x33333333u);
    bits = (bits + (bits >> 4)) & 0x0F0F0F0Fu;
    return((unsigned int) ((bits * 0x01010101u) >> 24));
}

/* The bit of the slot of a hash at a shift */
static uint32_t
slotBit(uint32_t hash, unsigned int shift) {
    return((uint32_t) 1 << ((hash >> shift) & 31));
}

/* The index of the slot of a bit in a node */
static unsigned int
slotIndex(const xp3MapNode *node, uint32_t bit) {
    return(bitCount(node->bitmap & (bit - 1)));
}

/* A node of count slots, which the caller fills in; NULL if memory
 * allocation failed */
static xp3MapNode *
nodeAlloc(size_t count) {
    xp3MapNode *node;

    if (count > (SIZE_MAX - sizeof(xp3MapNode)) / sizeof(xp3MapSlot))
        return(NULL);
    node = xmlMalloc(sizeof(xp3MapNode) + count * sizeof(xp3MapSlot));
    if (node == NULL)
        return(NULL);
    node->refs = 1;
    node->count = (unsigned int) count;
    node->bitmap = 0;
    return(node);
}

/* Release a reference to a node, freeing it with the last, and with
 * it the nodes and entries only it holds. Maps and function items
 * whose last reference goes are added to pending. The recursion is
 * bounded by XP3_MAP_DEPTH. */
static void
nodeDrop(xp3MapNode *node, xp3Pending *pending) {
    unsigned int i;

    if ((node == NULL) || (--node->refs > 0))
        return;
    for (i = 0; i < node->count; i++) {
        xp3MapSlot *slot = &node->slots[i];

        if (slot->child != NULL) {
            nodeDrop(slot->child, pending);
        } else {
            xp3AtomicUnref(slot->key);
            xp3ValueDrop(slot->value, pending);
        }
    }
    xmlFree(node);
}

/* Release a reference to a trie, freeing what only it holds */
static void
trieUnref(xp3MapNode *root) {
    xp3Pending pending = { NULL, NULL };

    nodeDrop(root, &pending);
    xp3PendingFree(&pending);
}

/*
 * Make the node at *ref the builder's own. Its parent is the builder's
 * already, so a node that only one reference holds belongs to the
 * builder alone. A node that others share too is replaced by a copy,
 * which shares the children and entries of the original.
 */
static xp3ErrCode
ownNode(xp3MapNode **ref) {
    xp3MapNode *node = *ref;
    xp3MapNode *copy;
    unsigned int i;

    if (node->refs == 1)
        return(XP3_ERR_OK);
    copy = nodeAlloc(node->count);
    if (copy == NULL)
        return(XP3_ERR_NO_MEMORY);
    copy->bitmap = node->bitmap;
    memcpy(copy->slots, node->slots, node->count * sizeof(xp3MapSlot));
    for (i = 0; i < copy->count; i++) {
        xp3MapSlot *slot = &copy->slots[i];

        if (slot->child != NULL) {
            slot->child->refs++;
        } else {
            xp3AtomicRef(slot->key);
            xp3ValueRef(slot->value);
        }
    }
    node->refs--;
    *ref = copy;
    return(XP3_ERR_OK);
}

/* Insert a slot at an index of the builder's own node at *ref, which
 * may move */
static xp3ErrCode
insertSlot(xp3MapNode **ref, unsigned int index, const xp3MapSlot *slot) {
    xp3MapNode *node = *ref;
    size_t count = (size_t) node->count + 1;

    if (count > (SIZE_MAX - sizeof(xp3MapNode)) / sizeof(xp3MapSlot))
        return(XP3_ERR_NO_MEMORY);
    node = xmlRealloc(node, sizeof(xp3MapNode) + count * sizeof(xp3MapSlot));
    if (node == NULL)
        return(XP3_ERR_NO_MEMORY);
    memmove(&node->slots[index + 1], &node->slots[index],
            (node->count - index) * sizeof(xp3MapSlot));
    node->slots[index] = *slot;
    node->count++;
    *ref = node;
    return(XP3_ERR_OK);
}

/* Remove the slot at an index of the builder's own node. The memory
 * is kept. */
static void
removeSlot(xp3MapNode *node, unsigned int index) {
    memmove(&node->slots[index], &node->slots[index + 1],
            (node->count - index - 1) * sizeof(xp3MapSlot));
    node->count--;
}

/*
 * A trie of two entries with different keys, starting at a shift: a
 * node with one child for each level at which their hashes agree,
 * then a node with both, a collision node if their hashes are equal.
 * The nodes are allocated first, so a failure leaves the entries
 * where they were.
 */
static xp3MapNode *
makePair(const xp3MapSlot *first, const xp3MapSlot *second,
         unsigned int shift) {
    xp3MapNode *nodes[XP3_MAP_DEPTH];
    xp3MapNode *last;
    unsigned int levels = 0;
    unsigned int at = shift;
    uint32_t firstBit;
    uint32_t secondBit;
    unsigned int i;

    while (!isCollision(at) &&
           (slotBit(first->hash, at) == slotBit(second->hash, at))) {
        levels++;
        at += XP3_MAP_BITS;
    }
    for (i = 0; i < levels; i++) {
        nodes[i] = nodeAlloc(1);
        if (nodes[i] == NULL)
            break;
    }
    last = (i == levels) ? nodeAlloc(2) : NULL;
    if (last == NULL) {
        while (i > 0)
            xmlFree(nodes[--i]);
        return(NULL);
    }

    last->slots[0] = *first;
    last->slots[1] = *second;
    if (!isCollision(at)) {
        firstBit = slotBit(first->hash, at);
        secondBit = slotBit(second->hash, at);
        last->bitmap = firstBit | secondBit;
        if (secondBit < firstBit) {
            last->slots[0] = *second;
            last->slots[1] = *first;
        }
    }

    for (i = levels; i > 0; i--) {
        xp3MapNode *node = nodes[i - 1];

        node->bitmap = slotBit(first->hash,
                               shift + (i - 1) * XP3_MAP_BITS);
        node->slots[0].hash = first->hash;
        node->slots[0].child = last;
        node->slots[0].key = NULL;
        node->slots[0].value = NULL;
        last = node;
    }
    return(last);
}

/*
 * Keys
 *
 * op:same-key (F&O 3.1, 17.1.1) sorts keys into classes, and keys of
 * different classes are never the same: strings, xs:anyURI and
 * xs:untypedAtomic; the numbers; and each other primitive type, except
 * that the three duration types are one class. A class is named here
 * by one of its types.
 */

/* The class of a key */
static xp3TypeId
keyClass(const xp3Atomic *key) {
    xp3TypeId primitive = xp3TypePrimitive(key->type);

    switch (primitive) {
        case XP3_TYPE_ANY_URI:
        case XP3_TYPE_UNTYPED_ATOMIC:
            return(XP3_TYPE_STRING);
        case XP3_TYPE_FLOAT:
        case XP3_TYPE_DOUBLE:
            return(XP3_TYPE_DECIMAL);
        default:
            return(primitive);
    }
}

/* A float or double key as a double */
static double
keyDouble(const xp3Atomic *key) {
    if (xp3TypeRepresentation(key->type) == XP3_REP_FLOAT)
        return((double) key->u.f);
    return(key->u.d);
}

/* Whether a double is an integer that converts to int64_t exactly,
 * which it then sets */
static int
doubleToInt64(double value, int64_t *result) {
    if (!((value >= -9223372036854775808.0) &&
          (value < 9223372036854775808.0)) ||
        (floor(value) != value))
        return(0);
    *result = (int64_t) value;
    return(1);
}

/*
 * Whether two numbers are the same key: equal as exact decimals, NaN
 * equal to NaN, the infinities to themselves, and -0 to 0. A double
 * against a decimal is compared as its exact decimal (D16). Returns 1,
 * 0, or -1 if memory allocation failed.
 */
static int
numbersSame(const xp3Atomic *key1, const xp3Atomic *key2) {
    int dec1 = (xp3TypeRepresentation(key1->type) == XP3_REP_DECIMAL);
    int dec2 = (xp3TypeRepresentation(key2->type) == XP3_REP_DECIMAL);
    const xp3Decimal *dec;
    xp3Decimal *exact;
    double number;
    int64_t decInt;
    int64_t numberInt;
    int same;

    if (dec1 && dec2)
        return(xp3DecimalCompare(key1->u.dec, key2->u.dec) == 0);
    if (!dec1 && !dec2) {
        double d1 = keyDouble(key1);
        double d2 = keyDouble(key2);

        if (isnan(d1))
            return(isnan(d2) != 0);
        return(d1 == d2);
    }
    if (dec1) {
        dec = key1->u.dec;
        number = keyDouble(key2);
    } else {
        dec = key2->u.dec;
        number = keyDouble(key1);
    }
    if (!isfinite(number))
        return(0);
    if (xp3DecimalToInt64(dec, &decInt) == 0)
        return(doubleToInt64(number, &numberInt) && (numberInt == decInt));
    if (xp3DecimalFromDouble(number, &exact) != XP3_ERR_OK)
        return(-1);
    same = (xp3DecimalCompare(dec, exact) == 0);
    xp3DecimalFree(exact);
    return(same);
}

/* Whether two strings that may be NULL for "" are equal */
static int
sameString(const xmlChar *str1, const xmlChar *str2) {
    if (str1 == NULL)
        str1 = BAD_CAST "";
    if (str2 == NULL)
        str2 = BAD_CAST "";
    return(xmlStrEqual(str1, str2));
}

/**
 * Whether two atomic values are the same key, op:same-key (F&O 3.1,
 * 17.1.1): strings by codepoints, never by a collation; numbers by
 * exact value, so 1 and 1.0e0 are the same key but 0.1 and 0.1e0 are
 * not; dates and times as eq compares them, if both have a timezone
 * or neither has, without the implicit timezone; other values as eq
 * compares them. Keys of different classes are never the same, and
 * comparing raises no error.
 *
 * @param key1  the first key
 * @param key2  the second key
 * @returns 1 or 0, or -1 if memory allocation failed
 */
int
xp3MapSameKey(const xp3Atomic *key1, const xp3Atomic *key2) {
    xp3TypeId cls = keyClass(key1);
    xp3Instant instant1;
    xp3Instant instant2;

    if (keyClass(key2) != cls)
        return(0);
    switch (xp3TypeRepresentation(key1->type)) {
        case XP3_REP_STRING:
            return(xmlStrEqual(key1->u.str, key2->u.str));
        case XP3_REP_DECIMAL:
        case XP3_REP_FLOAT:
        case XP3_REP_DOUBLE:
            return(numbersSame(key1, key2));
        case XP3_REP_BOOLEAN:
            return(key1->u.boolean == key2->u.boolean);
        case XP3_REP_BINARY:
            return((key1->u.bin.len == key2->u.bin.len) &&
                   ((key1->u.bin.len == 0) ||
                    (memcmp(key1->u.bin.data, key2->u.bin.data,
                            key1->u.bin.len) == 0)));
        case XP3_REP_DURATION:
            return((key1->u.dur.months == key2->u.dur.months) &&
                   (key1->u.dur.seconds == key2->u.dur.seconds) &&
                   (key1->u.dur.nanoseconds == key2->u.dur.nanoseconds));
        case XP3_REP_QNAME:
            return(sameString(key1->u.qname.uri, key2->u.qname.uri) &&
                   xmlStrEqual(key1->u.qname.local, key2->u.qname.local));
        case XP3_REP_DATE_TIME:
            if (key1->u.dt.hasTimezone != key2->u.dt.hasTimezone)
                return(0);
            /* Without a timezone, both are compared as if in UTC */
            instant1 = xp3DateTimeInstant(key1->type, &key1->u.dt, 0);
            instant2 = xp3DateTimeInstant(key2->type, &key2->u.dt, 0);
            return(xp3InstantCompare(&instant1, &instant2) == 0);
        default:
            return(0);
    }
}

/* The finaliser of splitmix64, which spreads every bit of x over the
 * result */
static uint64_t
mix64(uint64_t x) {
    x ^= x >> 30;
    x *= 0xBF58476D1CE4E5B9ULL;
    x ^= x >> 27;
    x *= 0x94D049BB133111EBULL;
    x ^= x >> 31;
    return(x);
}

/* Add a number to a hash */
static uint64_t
hashNumber(uint64_t hash, uint64_t number) {
    return(mix64(hash ^ mix64(number)));
}

/* Add bytes to a hash: FNV-1a, then mixed in */
static uint64_t
hashBytes(uint64_t hash, const unsigned char *data, size_t len) {
    uint64_t fnv = 0xCBF29CE484222325ULL;
    size_t i;

    for (i = 0; i < len; i++)
        fnv = (fnv ^ data[i]) * 0x100000001B3ULL;
    return(hashNumber(hash, fnv ^ (uint64_t) len));
}

/* Add a string that may be NULL for "" to a hash */
static uint64_t
hashString(uint64_t hash, const xmlChar *str) {
    if (str == NULL)
        return(hashBytes(hash, NULL, 0));
    return(hashBytes(hash, str, strlen((const char *) str)));
}

/* The bits of a double, with -0 as 0 */
static uint64_t
doubleBits(double value) {
    uint64_t bits;

    if (value == 0)
        value = 0;
    memcpy(&bits, &value, sizeof(bits));
    return(bits);
}

/* The NaN marker of the hash, whatever the NaN's bits */
#define XP3_MAP_NAN_HASH 0x7FF8000000000000ULL

/*
 * Add a number to a hash, by its exact value, so that numbers that
 * numbersSame() equates hash alike:
 *
 *   - an integer within int64_t, of any of the three types, by its
 *     value as an int64_t;
 *   - any other float or double, by the bits of the double, after -0
 *     became 0, and NaN by one marker;
 *   - any other decimal by the bits of the double it equals exactly,
 *     tested with the exact decimal of that double (D16), and a
 *     decimal that equals no double by its canonical digits, which
 *     no other number shares.
 *
 * Each value takes exactly one of these ways, whatever its type.
 * Returns 0, or -1 if memory allocation failed.
 */
static int
hashNumberKey(uint64_t *hash, const xp3Atomic *key) {
    const xp3Decimal *dec = key->u.dec;
    xp3Decimal *exact;
    xmlChar *digits;
    double number;
    int64_t integer;
    int same;

    if (xp3TypeRepresentation(key->type) != XP3_REP_DECIMAL) {
        number = keyDouble(key);
        if (isnan(number))
            *hash = hashNumber(*hash, XP3_MAP_NAN_HASH);
        else if (doubleToInt64(number, &integer))
            *hash = hashNumber(*hash, (uint64_t) integer);
        else
            *hash = hashNumber(*hash, doubleBits(number));
        return(0);
    }
    if (xp3DecimalToInt64(dec, &integer) == 0) {
        *hash = hashNumber(*hash, (uint64_t) integer);
        return(0);
    }
    /* NaN only if memory allocation failed */
    number = xp3DecimalToDouble(dec);
    if (isnan(number))
        return(-1);
    if (isfinite(number)) {
        if (xp3DecimalFromDouble(number, &exact) != XP3_ERR_OK)
            return(-1);
        same = (xp3DecimalCompare(dec, exact) == 0);
        xp3DecimalFree(exact);
        if (same) {
            *hash = hashNumber(*hash, doubleBits(number));
            return(0);
        }
    }
    digits = xp3DecimalToString(dec);
    if (digits == NULL)
        return(-1);
    *hash = hashString(*hash, digits);
    xmlFree(digits);
    return(0);
}

/**
 * Compute the hash of a key, which is the same on every platform and
 * in every run (D86). It agrees with xp3MapSameKey(): it starts from
 * the class of the key, and adds exactly what the comparison of that
 * class looks at, in a form that is the same for every type of the
 * class: the codepoints of a string, the exact value of a number
 * (hashNumberKey()), the months and seconds of a duration, the
 * namespace and local name of a QName, and for a date or time whether
 * it has a timezone and its instant in UTC, which is how eq compares
 * values of one primitive type. So keys that are the same have the
 * same hash, whatever their types.
 *
 * @param key   the key
 * @param hash  set to the hash
 * @returns 0, or -1 if memory allocation failed
 */
int
xp3MapHash(const xp3Atomic *key, uint32_t *hash) {
    uint64_t value = mix64((uint64_t) keyClass(key));
    xp3Instant instant;

    switch (xp3TypeRepresentation(key->type)) {
        case XP3_REP_STRING:
            value = hashString(value, key->u.str);
            break;
        case XP3_REP_DECIMAL:
        case XP3_REP_FLOAT:
        case XP3_REP_DOUBLE:
            if (hashNumberKey(&value, key) < 0)
                return(-1);
            break;
        case XP3_REP_BOOLEAN:
            value = hashNumber(value, (uint64_t) key->u.boolean);
            break;
        case XP3_REP_BINARY:
            value = hashBytes(value, key->u.bin.data, key->u.bin.len);
            break;
        case XP3_REP_DURATION:
            value = hashNumber(value, (uint64_t) key->u.dur.months);
            value = hashNumber(value, (uint64_t) key->u.dur.seconds);
            value = hashNumber(value, (uint64_t) key->u.dur.nanoseconds);
            break;
        case XP3_REP_QNAME:
            value = hashString(value, key->u.qname.uri);
            value = hashString(value, key->u.qname.local);
            break;
        case XP3_REP_DATE_TIME:
            instant = xp3DateTimeInstant(key->type, &key->u.dt, 0);
            value = hashNumber(value, (uint64_t) key->u.dt.hasTimezone);
            value = hashNumber(value, (uint64_t) instant.seconds);
            value = hashNumber(value, (uint64_t) instant.nanoseconds);
            break;
        default:
            break;
    }
    *hash = (uint32_t) (value ^ (value >> 32));
    return(0);
}

/* Compare two keys, counting the work: a key compared, and the bytes
 * of both */
static int
keysSame(const xp3Atomic *key1, const xp3Atomic *key2, xp3MapWork *work) {
    work->steps++;
    work->bytes += (uint64_t) xp3AtomicSize(key1, SIZE_MAX) +
                   xp3AtomicSize(key2, SIZE_MAX);
    return(xp3MapSameKey(key1, key2));
}

/* Hash a key, counting its bytes. Returns 0, or -1 if memory
 * allocation failed. */
static int
keyHash(const xp3Atomic *key, uint32_t *hash, xp3MapWork *work) {
    work->bytes += xp3AtomicSize(key, SIZE_MAX);
    return(xp3MapHash(key, hash));
}

/*
 * Find the entry of a key in a trie. Returns 1 and sets *found, 0 if
 * the key isn't there, or -1 if memory allocation failed.
 */
static int
trieFind(const xp3MapNode *node, uint32_t hash, const xp3Atomic *key,
         const xp3MapSlot **found, xp3MapWork *work) {
    unsigned int shift = 0;
    unsigned int i;
    int same;

    while (node != NULL) {
        const xp3MapSlot *slot;
        uint32_t bit;

        if (isCollision(shift)) {
            for (i = 0; i < node->count; i++) {
                same = keysSame(node->slots[i].key, key, work);
                if (same != 0) {
                    *found = &node->slots[i];
                    return(same);
                }
            }
            return(0);
        }
        bit = slotBit(hash, shift);
        if ((node->bitmap & bit) == 0)
            return(0);
        slot = &node->slots[slotIndex(node, bit)];
        if (slot->child == NULL) {
            if (slot->hash != hash)
                return(0);
            *found = slot;
            return(keysSame(slot->key, key, work));
        }
        node = slot->child;
        shift += XP3_MAP_BITS;
    }
    return(0);
}

/* Replace the key and value of an entry, taking over the new ones */
static void
replaceEntry(xp3MapSlot *slot, xp3Atomic *key, xp3Value *value) {
    xp3AtomicUnref(slot->key);
    xp3ValueUnref(slot->value);
    slot->key = key;
    slot->value = value;
}

/*
 * Put an entry into the builder's trie, replacing the key and value of
 * the same key if there is one. Takes over the key and value on
 * success only. Sets *added to whether the trie has a new entry.
 */
static xp3ErrCode
triePut(xp3MapBuilder *builder, const xp3MapSlot *entry, int *added,
        xp3MapWork *work) {
    xp3MapNode **ref = &builder->root;
    unsigned int shift = 0;
    xp3ErrCode err;
    unsigned int i;
    int same;

    *added = 0;
    if (*ref == NULL) {
        *ref = nodeAlloc(0);
        if (*ref == NULL)
            return(XP3_ERR_NO_MEMORY);
    }
    for (;;) {
        xp3MapNode *node;
        xp3MapNode *child;
        xp3MapSlot *slot;
        uint32_t bit;

        err = ownNode(ref);
        if (err != XP3_ERR_OK)
            return(err);
        node = *ref;
        if (isCollision(shift)) {
            for (i = 0; i < node->count; i++) {
                same = keysSame(node->slots[i].key, entry->key, work);
                if (same < 0)
                    return(XP3_ERR_NO_MEMORY);
                if (same) {
                    replaceEntry(&node->slots[i], entry->key, entry->value);
                    return(XP3_ERR_OK);
                }
            }
            err = insertSlot(ref, node->count, entry);
            *added = (err == XP3_ERR_OK);
            return(err);
        }
        bit = slotBit(entry->hash, shift);
        if ((node->bitmap & bit) == 0) {
            err = insertSlot(ref, slotIndex(node, bit), entry);
            if (err != XP3_ERR_OK)
                return(err);
            (*ref)->bitmap |= bit;
            *added = 1;
            return(XP3_ERR_OK);
        }
        slot = &node->slots[slotIndex(node, bit)];
        if (slot->child != NULL) {
            ref = &slot->child;
            shift += XP3_MAP_BITS;
            continue;
        }
        if (slot->hash == entry->hash) {
            same = keysSame(slot->key, entry->key, work);
            if (same < 0)
                return(XP3_ERR_NO_MEMORY);
            if (same) {
                replaceEntry(slot, entry->key, entry->value);
                return(XP3_ERR_OK);
            }
        }
        /* Another key in the slot: both go one level down */
        child = makePair(slot, entry, shift + XP3_MAP_BITS);
        if (child == NULL)
            return(XP3_ERR_NO_MEMORY);
        slot->child = child;
        slot->key = NULL;
        slot->value = NULL;
        *added = 1;
        return(XP3_ERR_OK);
    }
}

/*
 * Remove the entry of a key from the builder's trie below *ref, at a
 * shift, and the nodes that become empty. A key that isn't there is
 * ignored. The recursion is bounded by XP3_MAP_DEPTH.
 */
static xp3ErrCode
nodeRemove(xp3MapNode **ref, unsigned int shift, uint32_t hash,
           const xp3Atomic *key, xp3MapWork *work) {
    xp3MapNode *node;
    xp3MapSlot *slot;
    xp3ErrCode err;
    unsigned int index;
    uint32_t bit;
    int same = 0;

    err = ownNode(ref);
    if (err != XP3_ERR_OK)
        return(err);
    node = *ref;
    if (isCollision(shift)) {
        for (index = 0; index < node->count; index++) {
            same = keysSame(node->slots[index].key, key, work);
            if (same != 0)
                break;
        }
        if (same <= 0)
            return((same < 0) ? XP3_ERR_NO_MEMORY : XP3_ERR_OK);
        slot = &node->slots[index];
        xp3AtomicUnref(slot->key);
        xp3ValueUnref(slot->value);
        removeSlot(node, index);
    } else {
        bit = slotBit(hash, shift);
        if ((node->bitmap & bit) == 0)
            return(XP3_ERR_OK);
        index = slotIndex(node, bit);
        slot = &node->slots[index];
        if (slot->child != NULL) {
            err = nodeRemove(&slot->child, shift + XP3_MAP_BITS, hash, key,
                             work);
            if ((err != XP3_ERR_OK) || (slot->child != NULL))
                return(err);
        } else {
            if (slot->hash == hash)
                same = keysSame(slot->key, key, work);
            if (same <= 0)
                return((same < 0) ? XP3_ERR_NO_MEMORY : XP3_ERR_OK);
            xp3AtomicUnref(slot->key);
            xp3ValueUnref(slot->value);
        }
        removeSlot(node, index);
        node->bitmap &= ~bit;
    }
    if (node->count == 0) {
        xmlFree(node);
        *ref = NULL;
    }
    return(XP3_ERR_OK);
}

/*
 * Maps
 */

/**
 * Add a reference to a map.
 *
 * @param map  the map, may be NULL
 * @returns map
 */
xp3Map *
xp3MapRef(xp3Map *map) {
    if ((map != NULL) && (map->refs >= 0))
        map->refs++;
    return(map);
}

/**
 * Release a reference to a map while another item is freed: if it was
 * the last, the map is added to pending, for the loop of
 * xp3PendingFree() to free. NULL is ignored.
 *
 * @param map      the map
 * @param pending  the items to free
 */
void
xp3MapDrop(xp3Map *map, xp3Pending *pending) {
    if ((map == NULL) || (map->refs < 0) || (--map->refs > 0))
        return;
    map->next = pending->maps;
    pending->maps = map;
}

/**
 * Free a map whose last reference went, and the nodes and entries only
 * it holds. The maps and function items in its values whose last
 * reference goes are added to pending, so that maps nested in values
 * to any depth are freed without recursion (D88). Only
 * xp3PendingFree() calls it.
 *
 * @param map      the map
 * @param pending  the items to free
 */
void
xp3MapFree(xp3Map *map, xp3Pending *pending) {
    nodeDrop(map->root, pending);
    xmlFree(map);
}

/**
 * Release a reference to a map, freeing it with the last, and with it
 * every item that only it held, in a loop. NULL is ignored.
 *
 * @param map  the map
 */
void
xp3MapUnref(xp3Map *map) {
    xp3Pending pending = { NULL, NULL };

    xp3MapDrop(map, &pending);
    xp3PendingFree(&pending);
}

/**
 * Make an item for a map. Takes over the reference.
 *
 * @param map  the map
 * @returns the item
 */
xp3Item
xp3ItemFromMap(xp3Map *map) {
    xp3Item item;

    item.kind = XP3_ITEM_MAP;
    item.u.map = map;
    return(item);
}

/* Look a key up in a trie, as xp3MapGet() does */
static int
trieGet(const xp3MapNode *root, const xp3Atomic *key, xp3Value **value,
        xp3MapWork *work) {
    const xp3MapSlot *slot = NULL;
    uint32_t hash;
    int found;

    *value = NULL;
    if (root == NULL)
        return(0);
    if (keyHash(key, &hash, work) < 0)
        return(-1);
    found = trieFind(root, hash, key, &slot, work);
    if (found > 0)
        *value = xp3ValueRef(slot->value);
    return(found);
}

/**
 * Look a key up in a map, by op:same-key.
 *
 * @param map    the map
 * @param key    the key
 * @param value  set to the value with a reference, or to NULL
 * @param work   the work, to which this adds
 * @returns 1 if the map has the key, 0 if not, or -1 if memory
 *          allocation failed
 */
int
xp3MapGet(const xp3Map *map, const xp3Atomic *key, xp3Value **value,
          xp3MapWork *work) {
    return(trieGet(map->root, key, value, work));
}

/**
 * Start iterating over the entries of a map, in the order of map:keys
 * (D86). The iterator holds no reference, so the map must stay alive
 * while it is used.
 *
 * @param iter  the iterator
 * @param map   the map
 */
void
xp3MapIterInit(xp3MapIter *iter, const xp3Map *map) {
    iter->depth = 0;
    if (map->root == NULL)
        return;
    iter->nodes[0] = map->root;
    iter->positions[0] = 0;
    iter->depth = 1;
}

/**
 * Get the next entry. The key and value are borrowed from the map.
 *
 * @param iter   the iterator
 * @param key    set to the key
 * @param value  set to the value
 * @returns 1 if there was an entry, 0 at the end
 */
int
xp3MapIterNext(xp3MapIter *iter, xp3Atomic **key, xp3Value **value) {
    while (iter->depth > 0) {
        int top = iter->depth - 1;
        const xp3MapNode *node = iter->nodes[top];
        const xp3MapSlot *slot;

        if (iter->positions[top] >= node->count) {
            iter->depth--;
            continue;
        }
        slot = &node->slots[iter->positions[top]++];
        if (slot->child != NULL) {
            iter->nodes[iter->depth] = slot->child;
            iter->positions[iter->depth] = 0;
            iter->depth++;
            continue;
        }
        *key = slot->key;
        *value = slot->value;
        return(1);
    }
    return(0);
}

/*
 * Building
 */

/**
 * Start building an empty map.
 *
 * @param builder   the builder
 * @param max       the most entries the map may have
 * @param maxBytes  the most payload bytes (xp3AtomicSize()) of its
 *                  keys and values, as a fold limits a sequence, or 0
 *                  for no limit, which leaves them uncounted
 */
void
xp3MapBuilderInit(xp3MapBuilder *builder, size_t max, size_t maxBytes) {
    builder->root = NULL;
    builder->size = 0;
    builder->bytes = 0;
    builder->max = max;
    builder->maxBytes = maxBytes;
}

/**
 * Start a builder that xp3MapBuilderInit() initialized from the entries
 * of a map. They stay shared with the map until the builder changes
 * them.
 *
 * @param builder  the builder, empty
 * @param map      the map
 */
void
xp3MapBuilderStart(xp3MapBuilder *builder, const xp3Map *map) {
    builder->root = map->root;
    if (builder->root != NULL)
        builder->root->refs++;
    builder->size = map->size;
    builder->bytes = map->bytes;
}

/* The payload bytes of a value, counted up to just past max: those of
 * its atomic values and maps */
static size_t
valueBytes(const xp3Value *value, size_t max) {
    size_t bytes = 0;
    xp3Iter iter;
    xp3Item item;

    if (value->shape == XP3_SEQ_RANGE)
        return(0);
    xp3IterInit(&iter, value);
    while ((bytes <= max) && (xp3IterNext(&iter, &item) > 0)) {
        if (item.kind == XP3_ITEM_ATOMIC)
            bytes += xp3AtomicSize(item.u.atomic, max - bytes);
        else if (item.kind == XP3_ITEM_MAP)
            bytes += item.u.map->bytes;
        xp3ItemUnref(item);
    }
    return(bytes);
}

/**
 * Put an entry into a map being built. Keys and values are copied out
 * of the constants of a compiled expression (xp3AtomicDetach(),
 * xp3ValueDetach()), which counts the items looked at and the bytes
 * copied as work, so that maps never hold constants. Takes over the
 * references to key and value, also on failure.
 *
 * @param builder  the builder
 * @param key      the key
 * @param value    the value
 * @param mode     what to do if the map has the same key already:
 *                 keep its entry, or replace its key and value
 * @param found    set to whether the map had the same key
 * @param work     the work, to which this adds
 * @returns XP3_ERR_OK, XP3_ERR_LIMIT past builder->max entries or
 *          builder->maxBytes bytes, or XP3_ERR_NO_MEMORY; the builder
 *          stays usable after a failure
 */
xp3ErrCode
xp3MapBuilderPut(xp3MapBuilder *builder, xp3Atomic *key, xp3Value *value,
                 xp3MapPutMode mode, int *found, xp3MapWork *work) {
    const xp3MapSlot *slot;
    xp3MapSlot entry;
    xp3ErrCode err = XP3_ERR_OK;
    size_t items;
    size_t copied;
    size_t bytes = 0;
    int added;
    int there = 0;

    *found = 0;
    if (keyHash(key, &entry.hash, work) < 0) {
        err = XP3_ERR_NO_MEMORY;
        goto drop;
    }
    /* The key must be known to be new before the limit refuses it */
    if ((mode == XP3_MAP_KEEP) || (builder->size >= builder->max)) {
        there = trieFind(builder->root, entry.hash, key, &slot, work);
        if (there < 0) {
            err = XP3_ERR_NO_MEMORY;
            goto drop;
        }
        *found = there;
        if (there && (mode == XP3_MAP_KEEP))
            goto drop;
        if (!there && (builder->size >= builder->max)) {
            err = XP3_ERR_LIMIT;
            goto drop;
        }
    }
    if (builder->maxBytes > 0) {
        size_t room = builder->maxBytes - builder->bytes;

        bytes = xp3AtomicSize(key, room);
        if (bytes <= room)
            bytes += valueBytes(value, room - bytes);
        if (bytes > room) {
            err = XP3_ERR_LIMIT;
            goto drop;
        }
    }

    items = xp3ValueDetachWork(value, &copied);
    work->steps += items;
    work->bytes += copied;
    key = xp3AtomicDetach(key);
    value = xp3ValueDetach(value);
    if ((key == NULL) || (value == NULL)) {
        err = XP3_ERR_NO_MEMORY;
        goto drop;
    }
    entry.child = NULL;
    entry.key = key;
    entry.value = value;
    err = triePut(builder, &entry, &added, work);
    if (err != XP3_ERR_OK)
        goto drop;
    if (added)
        builder->size++;
    *found = !added;
    builder->bytes += bytes;
    return(XP3_ERR_OK);

drop:
    xp3AtomicUnref(key);
    xp3ValueUnref(value);
    return(err);
}

/**
 * Remove the entry of a key from a map being built. A key the map
 * doesn't have is ignored.
 *
 * @param builder  the builder
 * @param key      the key
 * @param work     the work, to which this adds
 * @returns XP3_ERR_OK or XP3_ERR_NO_MEMORY; the builder stays usable
 *          after a failure
 */
xp3ErrCode
xp3MapBuilderRemove(xp3MapBuilder *builder, const xp3Atomic *key,
                    xp3MapWork *work) {
    const xp3MapSlot *slot;
    xp3ErrCode err;
    uint32_t hash;
    int there;

    if (builder->root == NULL)
        return(XP3_ERR_OK);
    if (keyHash(key, &hash, work) < 0)
        return(XP3_ERR_NO_MEMORY);
    /* Look first, so that a shared path isn't copied for nothing */
    there = trieFind(builder->root, hash, key, &slot, work);
    if (there <= 0)
        return((there < 0) ? XP3_ERR_NO_MEMORY : XP3_ERR_OK);
    err = nodeRemove(&builder->root, 0, hash, key, work);
    if (err == XP3_ERR_OK)
        builder->size--;
    return(err);
}

/**
 * Look a key up in a map being built, as xp3MapGet() does.
 *
 * @param builder  the builder
 * @param key      the key
 * @param value    set to the value with a reference, or to NULL
 * @param work     the work, to which this adds
 * @returns 1 if the map has the key, 0 if not, or -1 if memory
 *          allocation failed
 */
int
xp3MapBuilderGet(const xp3MapBuilder *builder, const xp3Atomic *key,
                 xp3Value **value, xp3MapWork *work) {
    return(trieGet(builder->root, key, value, work));
}

/**
 * Turn the entries collected into a map. The builder is empty
 * afterwards, also on failure.
 *
 * @param builder  the builder
 * @returns the map with one reference, or NULL if memory allocation
 *          failed
 */
xp3Map *
xp3MapBuilderFinish(xp3MapBuilder *builder) {
    xp3Map *map = xmlMalloc(sizeof(*map));

    if (map == NULL) {
        xp3MapBuilderClear(builder);
        return(NULL);
    }
    map->refs = 1;
    map->next = NULL;
    map->size = builder->size;
    map->bytes = builder->bytes;
    map->root = builder->root;
    builder->root = NULL;
    builder->size = 0;
    builder->bytes = 0;
    return(map);
}

/**
 * Abandon a map being built, releasing its entries.
 *
 * @param builder  the builder
 */
void
xp3MapBuilderClear(xp3MapBuilder *builder) {
    trieUnref(builder->root);
    builder->root = NULL;
    builder->size = 0;
    builder->bytes = 0;
}

/*
 * Maps in the API (xpath3.h)
 */

/* The map at a position of a sequence, borrowed from it, or NULL if
 * there is no such item or it is not a map */
static const xp3Map *
sequenceMap(const xp3Sequence *seq, size_t index) {
    xp3Item item;

    if ((seq == NULL) || (index >= xp3ValueCount(seq)) ||
        (seq->shape == XP3_SEQ_RANGE) ||
        (xp3ValueItemAt(seq, index, &item) <= 0))
        return(NULL);
    /* The sequence holds the item */
    xp3ItemUnref(item);
    if (item.kind != XP3_ITEM_MAP)
        return(NULL);
    return(item.u.map);
}

/**
 * Get the number of entries of a map.
 *
 * @param seq    the sequence
 * @param index  the 0-based position of the map
 * @param size   set to the number of entries on success
 * @returns 0 on success, or -1 if the item is not a map, there is no
 *          such item, or size is NULL
 */
int
xp3SequenceMapSize(const xp3Sequence *seq, size_t index, size_t *size) {
    const xp3Map *map = sequenceMap(seq, index);

    if ((map == NULL) || (size == NULL))
        return(-1);
    *size = map->size;
    return(0);
}

/**
 * Get the keys of a map, as map:keys returns them (F&O 3.1, 17.1.4):
 * a sequence of atomic values, in an order that depends only on the
 * keys and the order in which the map was built, the same in every
 * run and on every platform.
 *
 * @param seq    the sequence
 * @param index  the 0-based position of the map
 * @returns the keys, to be freed with xp3FreeSequence(), or NULL if
 *          the item is not a map, there is no such item, or memory
 *          allocation failed
 */
xp3Sequence *
xp3SequenceMapKeys(const xp3Sequence *seq, size_t index) {
    const xp3Map *map = sequenceMap(seq, index);
    xp3SeqBuilder builder;
    xp3MapIter iter;
    xp3Atomic *key;
    xp3Value *value;

    if (map == NULL)
        return(NULL);
    xp3SeqBuilderInit(&builder);
    if (builder.max < map->size)
        builder.max = map->size;
    xp3MapIterInit(&iter, map);
    while (xp3MapIterNext(&iter, &key, &value) > 0) {
        xp3Item item = xp3ItemFromAtomic(xp3AtomicRef(key));

        if (xp3SeqBuilderAdd(&builder, item) != XP3_ERR_OK) {
            xp3SeqBuilderClear(&builder);
            return(NULL);
        }
    }
    return(xp3SeqBuilderFinish(&builder));
}

/**
 * Look a key up in a map, as map:get does (F&O 3.1, 17.1.6): keys are
 * compared by op:same-key (17.1.1), so strings by codepoints and
 * numbers by exact value, 1 and 1.0e0 being the same key.
 *
 * @param seq    the sequence
 * @param index  the 0-based position of the map
 * @param key    a sequence of one atomic value, the key
 * @returns the value of the key, or the empty sequence if the map
 *          doesn't have it, to be freed with xp3FreeSequence(); NULL if
 *          the item is not a map, there is no such item, key is not
 *          one atomic value, or memory allocation failed
 */
xp3Sequence *
xp3SequenceMapGet(const xp3Sequence *seq, size_t index,
                  const xp3Sequence *key) {
    const xp3Map *map = sequenceMap(seq, index);
    xp3MapWork work = { 0, 0 };
    xp3Value *value;
    xp3Item item;
    int found;

    if ((map == NULL) || (key == NULL) || (xp3ValueCount(key) != 1) ||
        (xp3ValueItemAt(key, 0, &item) <= 0))
        return(NULL);
    if (item.kind != XP3_ITEM_ATOMIC) {
        xp3ItemUnref(item);
        return(NULL);
    }
    found = xp3MapGet(map, item.u.atomic, &value, &work);
    xp3ItemUnref(item);
    if (found < 0)
        return(NULL);
    if (found == 0)
        return(xp3ValueEmpty());
    return(value);
}

/**
 * Create a sequence of one map, from pairs of a key and a value, as a
 * map constructor would (XPath 3.1, 3.11.1.1). The arguments stay the
 * caller's: the map holds references to the values, or copies of the
 * parts that belong to a compiled expression, such as the arguments of
 * an extension function, so that it can outlive it. The order of the
 * pairs doesn't matter, except for the order of keys in a collision of
 * their hashes.
 *
 * @param keys    the keys, each a sequence of one atomic value; may be
 *                NULL if count is 0
 * @param values  the values, any sequences; may be NULL if count is 0
 * @param count   the number of pairs
 * @param error   where to store the error, or NULL. It is set to NULL
 *                on success, and must be freed with xp3ErrorFree()
 *                otherwise.
 * @returns the sequence, to be freed with xp3FreeSequence(), or NULL on
 *          error: XPTY0004 if a key is not one atomic value, XQDY0137
 *          if two keys are the same key, or NO_MEMORY. A NULL array or
 *          sequence, or more than 10 million pairs, return NULL
 *          without an error.
 */
xp3Sequence *
xp3NewMapSequence(xp3Sequence **keys, xp3Sequence **values, size_t count,
                  xp3Error **error) {
    xp3MapBuilder builder;
    xp3MapWork work = { 0, 0 };
    xp3Error *err = NULL;
    xp3Value *seq;
    xp3Map *map;
    size_t i;

    if (error != NULL)
        *error = NULL;
    if ((((keys == NULL) || (values == NULL)) && (count > 0)) ||
        (count > XP3_MAX_SEQUENCE_ITEMS))
        return(NULL);
    xp3MapBuilderInit(&builder, XP3_MAX_SEQUENCE_ITEMS, 0);
    for (i = 0; i < count; i++) {
        xp3Item key;
        xp3ErrCode code;
        int found;

        if ((keys[i] == NULL) || (values[i] == NULL)) {
            xp3MapBuilderClear(&builder);
            return(NULL);
        }
        if (xp3ValueCount(keys[i]) != 1) {
            err = xp3ErrorNew(XP3_ERR_XPTY0004, 0, 0, "key %lu is not one "
                              "atomic value", (unsigned long) i + 1);
            goto error;
        }
        if (xp3ValueItemAt(keys[i], 0, &key) <= 0) {
            err = xp3ErrorNoMemory();
            goto error;
        }
        if (key.kind != XP3_ITEM_ATOMIC) {
            xp3ItemUnref(key);
            err = xp3ErrorNew(XP3_ERR_XPTY0004, 0, 0, "key %lu is not an "
                              "atomic value", (unsigned long) i + 1);
            goto error;
        }
        code = xp3MapBuilderPut(&builder, key.u.atomic,
                                xp3ValueRef(values[i]), XP3_MAP_KEEP,
                                &found, &work);
        if (code != XP3_ERR_OK) {
            err = xp3ErrorNoMemory();
            goto error;
        }
        if (found) {
            err = xp3ErrorNew(XP3_ERR_XQDY0137, 0, 0, "key %lu is the "
                              "same key as an earlier one",
                              (unsigned long) i + 1);
            goto error;
        }
    }
    map = xp3MapBuilderFinish(&builder);
    seq = NULL;
    if (map != NULL)
        seq = xp3ValueSingle(xp3ItemFromMap(map));
    if ((seq == NULL) && (error != NULL))
        *error = xp3ErrorNoMemory();
    return(seq);

error:
    xp3MapBuilderClear(&builder);
    if (error != NULL)
        *error = err;
    else
        xp3ErrorFree(err);
    return(NULL);
}
