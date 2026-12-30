/**
 * @file
 *
 * @brief Items, atomic values and sequences (internal)
 *
 * @copyright Copyright (C) 2026 Antonio Nešić (nesic.antonio@gmail.com).
 * See COPYING for the status of this software.
 *
 * @author Antonio Nešić (nesic.antonio@gmail.com)
 */

#ifndef XP3_XP3VALUE_H
#define XP3_XP3VALUE_H

#include <stddef.h>
#include <stdint.h>

#include <libxml/tree.h>
#include <libxml/xmlstring.h>

#include <libxpath3/xpath3.h>
#include "private/xp3datetime.h"
#include "private/xp3decimal.h"
#include "private/xp3error.h"
#include "private/xp3types.h"

/*
 * Ownership. Atomic values, function items, maps, arrays and
 * sequences are reference counted and immutable once built
 * (doc/DESIGN.md 4.1). An xp3Item that holds an atomic value, a
 * function item, a map or an array owns one reference to it.
 * Functions document whether they take over a reference ("takes") or
 * add one. Nodes are borrowed from libxml2, except those of the trees
 * the library builds, whose items hold a reference to the tree
 * (xp3tree.h). Counts are not atomic, apart from those of trees: a
 * value belongs to one evaluation at a time, as libxml2's objects do.
 * The exception are constants (xp3ValueMakeConstant()), which compiled
 * expressions share between threads: their count is XP3_REFS_CONSTANT
 * and never changes.
 */

/* The count of constants and their atomic values */
#define XP3_REFS_CONSTANT (-1)

typedef struct _xp3Atomic xp3Atomic;
typedef struct _xp3Value xp3Value;
typedef struct _xp3FuncItem xp3FuncItem;
typedef struct _xp3Map xp3Map;
typedef struct _xp3Array xp3Array;

/* An item, passed by value. Its kind is xp3ItemKind from xpath3.h:
 * nodes are xmlNode pointers, borrowed unless the library built their
 * tree (xp3tree.h); atomic values, function items (xp3funcitem.h),
 * maps (xp3map.h) and arrays (xp3array.h) are counted. */
typedef struct {
    xp3ItemKind kind;
    union {
        xmlNodePtr node;
        xp3Atomic *atomic;
        xp3FuncItem *function;
        xp3Map *map;
        xp3Array *array;
    } u;
} xp3Item;

/*
 * The function items, maps and arrays whose last reference went while
 * another item was freed, each list linked through the items' next
 * fields. Items hold others without a bound on the depth: chains of
 * function items, maps in the values of maps, arrays in the members
 * of arrays. Freeing them in a loop over these lists, instead of
 * recursing, keeps any depth off the stack (doc/DESIGN.md 7.3).
 * xp3PendingFree() runs the loop.
 */
typedef struct {
    xp3FuncItem *funcs;
    xp3Map *maps;
    xp3Array *arrays;
} xp3Pending;

/*
 * An atomic value: a type and a payload, stored as the type's
 * representation says (xp3TypeRepresentation()).
 */
struct _xp3Atomic {
    int refs;
    xp3TypeId type;
    union {
        xmlChar *str;           /* XP3_REP_STRING */
        int boolean;            /* XP3_REP_BOOLEAN */
        xp3Decimal *dec;        /* XP3_REP_DECIMAL */
        float f;                /* XP3_REP_FLOAT */
        double d;               /* XP3_REP_DOUBLE */
        struct {
            unsigned char *data;
            size_t len;
        } bin;                  /* XP3_REP_BINARY */
        struct {
            xmlChar *uri;       /* NULL for no namespace */
            xmlChar *prefix;    /* NULL for no prefix */
            xmlChar *local;
        } qname;                /* XP3_REP_QNAME */
        xp3Duration dur;        /* XP3_REP_DURATION */
        xp3DateTime dt;         /* XP3_REP_DATE_TIME */
    } u;
};

/* Shapes of a sequence (doc/DESIGN.md 4.1) */
typedef enum {
    XP3_SEQ_EMPTY = 0,          /* the shared empty sequence */
    XP3_SEQ_SINGLE,             /* one item, stored inline */
    XP3_SEQ_ARRAY,              /* two or more items */
    XP3_SEQ_RANGE               /* consecutive integers, not expanded */
} xp3SeqShape;

/* A value, which in XDM is always a sequence */
struct _xp3Value {
    int refs;                   /* ignored for the shared empty value */
    xp3SeqShape shape;
    union {
        xp3Item single;
        struct {
            xp3Item *items;
            size_t count;
        } array;
        struct {
            int64_t first;
            int64_t last;       /* last >= first */
        } range;
    } u;
};

/* Iterator over a sequence. It does not hold a reference: the caller
 * keeps the value alive while iterating. */
typedef struct {
    const xp3Value *value;
    uint64_t pos;
} xp3Iter;

/*
 * Default limit on the number of items a builder collects, the same as
 * libxml2's limit on node-sets (XPATH_MAX_NODESET_LENGTH). Dynamic
 * contexts can change it. Ranges are not limited, because they are
 * never expanded.
 */
#define XP3_MAX_SEQUENCE_ITEMS 10000000

/* Collects items into a new sequence */
typedef struct {
    xp3Item *items;
    size_t count;
    size_t cap;
    size_t max;                 /* most items allowed, see
                                 * xp3SeqBuilderInit() */
    size_t maxBytes;            /* most bytes of atomic payloads
                                 * (xp3AtomicSize()), 0 for no limit */
    size_t bytes;               /* bytes of the items so far */
} xp3SeqBuilder;

/*
 * Atomic values
 */

/* The longest string, in bytes, of an atomic value
 * (xp3AtomicNewString()) */
#define XP3_STRING_MAX ((size_t) INT32_MAX)

xp3Atomic *
xp3AtomicNewString(xp3TypeId type, const xmlChar *str, size_t len);

xp3Atomic *
xp3AtomicNewBoolean(int value);

xp3Atomic *
xp3AtomicNewDecimal(xp3TypeId type, xp3Decimal *dec);

xp3Atomic *
xp3AtomicNewInteger(int64_t value);

xp3Atomic *
xp3AtomicNewFloat(float value);

xp3Atomic *
xp3AtomicNewDouble(double value);

xp3Atomic *
xp3AtomicNewBinary(xp3TypeId type, const unsigned char *data, size_t len);

xp3Atomic *
xp3AtomicNewQName(const xmlChar *uri, const xmlChar *prefix,
                  const xmlChar *local);

xp3Atomic *
xp3AtomicNewDateTime(xp3TypeId type, const xp3DateTime *value);

xp3Atomic *
xp3AtomicNewDuration(xp3TypeId type, const xp3Duration *value);

xp3Atomic *
xp3AtomicRef(xp3Atomic *atomic);

xp3Atomic *
xp3AtomicDetach(xp3Atomic *atomic);

void
xp3AtomicUnref(xp3Atomic *atomic);

size_t
xp3AtomicSize(const xp3Atomic *atomic, size_t max);

/*
 * Items
 */
xp3Item
xp3ItemFromNode(xmlNodePtr node);

xp3Item
xp3ItemFromAtomic(xp3Atomic *atomic);

xp3Item
xp3ItemRef(xp3Item item);

void
xp3ItemUnref(xp3Item item);

void
xp3ItemDrop(xp3Item item, xp3Pending *pending);

void
xp3PendingFree(xp3Pending *pending);

/*
 * Sequences
 */
xp3Value *
xp3ValueEmpty(void);

xp3Value *
xp3ValueSingle(xp3Item item);

xp3ErrCode
xp3ValueRange(int64_t first, int64_t last, xp3Value **res);

xp3Value *
xp3ValueRef(xp3Value *value);

xmlChar *
xp3AtomicToString(const xp3Atomic *atomic);

int
xp3ValueIsAtomic(const xp3Value *value);

xp3Value *
xp3ValueMakeConstant(const xp3Value *value);

void
xp3ValueFreeConstant(xp3Value *value);

xp3Value *
xp3ValueDetach(xp3Value *value);

size_t
xp3ValueDetachWork(const xp3Value *value, size_t *bytes);

size_t
xp3ValueBytes(const xp3Value *value, size_t max);

void
xp3ValueUnref(xp3Value *value);

void
xp3ValueDrop(xp3Value *value, xp3Pending *pending);

uint64_t
xp3ValueCount(const xp3Value *value);

int
xp3ValueItemAt(const xp3Value *value, uint64_t index, xp3Item *item);

void
xp3IterInit(xp3Iter *iter, const xp3Value *value);

int
xp3IterNext(xp3Iter *iter, xp3Item *item);

void
xp3SeqBuilderInit(xp3SeqBuilder *builder);

xp3ErrCode
xp3SeqBuilderAdd(xp3SeqBuilder *builder, xp3Item item);

xp3ErrCode
xp3SeqBuilderAddValue(xp3SeqBuilder *builder, const xp3Value *value);

xp3Value *
xp3SeqBuilderFinish(xp3SeqBuilder *builder);

void
xp3SeqBuilderClear(xp3SeqBuilder *builder);

#endif /* XP3_XP3VALUE_H */
