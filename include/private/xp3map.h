/**
 * @file
 *
 * @brief Maps (internal)
 *
 * @copyright Copyright (C) 2026 Antonio Nešić (nesic.antonio@gmail.com).
 * See COPYING for the status of this software.
 *
 * @author Antonio Nešić (nesic.antonio@gmail.com)
 */

#ifndef XP3_XP3MAP_H
#define XP3_XP3MAP_H

#include <stddef.h>
#include <stdint.h>

#include "private/xp3error.h"
#include "private/xp3value.h"

/*
 * A map (XDM 3.1, 2.8.2): a hash array mapped trie of entries, each an
 * atomic key and a value, with keys compared by op:same-key (F&O 3.1,
 * 17.1.1). Like other values it is reference counted and immutable
 * once built; its count is not atomic. Maps that differ in a few
 * entries share the rest of their trie (doc/DESIGN.md 4.1).
 *
 * A map holds no constants of a compiled expression: keys and values
 * are copied out of them when they are put in (xp3MapBuilderPut()),
 * so a map needs no expression to keep alive and can outlive the one
 * that made it.
 */

typedef struct _xp3MapNode xp3MapNode;

struct _xp3Map {
    int refs;
    xp3Map *next;               /* while it is freed: the next map to
                                 * free (xp3PendingFree()) */
    size_t size;                /* the number of entries */
    size_t bytes;               /* the payload bytes of the keys and
                                 * values (xp3AtomicSize()), counted
                                 * only while folding, see
                                 * xp3MapBuilderInit() */
    xp3MapNode *root;           /* one reference, NULL for an empty map */
};

/*
 * The work of map operations, for the caller to count as steps
 * (doc/DESIGN.md 7.3): the keys compared and the items of values
 * looked at, and the bytes of the keys hashed and compared and of the
 * values copied. Operations add to it.
 */
typedef struct {
    uint64_t steps;             /* keys compared, items looked at */
    uint64_t bytes;
} xp3MapWork;

/*
 * A map being built. It owns its trie alone, except for the parts it
 * shares with the map it started from, so it changes its own nodes in
 * place and copies a shared node only the first time it changes it.
 */
typedef struct {
    xp3MapNode *root;           /* one reference, or NULL */
    size_t size;
    size_t bytes;
    size_t max;                 /* the most entries */
    size_t maxBytes;            /* the most payload bytes, 0 for no
                                 * limit */
} xp3MapBuilder;

/* What xp3MapBuilderPut() does with a key that is there already */
typedef enum {
    XP3_MAP_KEEP = 0,           /* keep the entry, drop the new one */
    XP3_MAP_REPLACE             /* replace the key and the value */
} xp3MapPutMode;

/* The most nodes on a path through a map's trie: seven levels that
 * take 5, 5, 5, 5, 5, 5 and 2 bits of a 32-bit hash, then a node of
 * keys with equal hashes (xp3map.c) */
#define XP3_MAP_DEPTH 8

/* An iterator over the entries of a map, in the order of map:keys. It
 * holds no reference: the map must stay alive while it is used. */
typedef struct {
    const xp3MapNode *nodes[XP3_MAP_DEPTH];
    unsigned int positions[XP3_MAP_DEPTH];
    int depth;                  /* the nodes on the path, 0 at the end */
} xp3MapIter;

/*
 * Keys
 */
int
xp3MapHash64(const xp3Atomic *key, uint64_t *hash);

int
xp3MapHash(const xp3Atomic *key, uint32_t *hash);

int
xp3MapSameKey(const xp3Atomic *key1, const xp3Atomic *key2);

/*
 * Maps
 */
xp3Map *
xp3MapRef(xp3Map *map);

void
xp3MapUnref(xp3Map *map);

void
xp3MapDrop(xp3Map *map, xp3Pending *pending);

void
xp3MapFree(xp3Map *map, xp3Pending *pending);

xp3Item
xp3ItemFromMap(xp3Map *map);

int
xp3MapGet(const xp3Map *map, const xp3Atomic *key, xp3Value **value,
          xp3MapWork *work);

void
xp3MapIterInit(xp3MapIter *iter, const xp3Map *map);

int
xp3MapIterNext(xp3MapIter *iter, xp3Atomic **key, xp3Value **value);

/*
 * Building
 */
void
xp3MapBuilderInit(xp3MapBuilder *builder, size_t max, size_t maxBytes);

void
xp3MapBuilderStart(xp3MapBuilder *builder, const xp3Map *map);

xp3ErrCode
xp3MapBuilderPut(xp3MapBuilder *builder, xp3Atomic *key, xp3Value *value,
                 xp3MapPutMode mode, int *found, xp3MapWork *work);

xp3ErrCode
xp3MapBuilderRemove(xp3MapBuilder *builder, const xp3Atomic *key,
                    xp3MapWork *work);

int
xp3MapBuilderGet(const xp3MapBuilder *builder, const xp3Atomic *key,
                 xp3Value **value, xp3MapWork *work);

xp3Map *
xp3MapBuilderFinish(xp3MapBuilder *builder);

void
xp3MapBuilderClear(xp3MapBuilder *builder);

#endif /* XP3_XP3MAP_H */
