/*
 * xp3fnrandom.c: fn:random-number-generator
 *
 * Implementation of the function of F&O 3.1, 4.9.1,
 * https://www.w3.org/TR/2017/REC-xpath-functions-31-20170321/, bound
 * to its signatures in xp3func.c, and of the two hidden functions its
 * map holds as next and permute (xp3FuncHidden()).
 *
 * The generator is SplitMix64: a 64-bit state that each number adds a
 * fixed odd constant to, and a mixing function of the new state that
 * gives the number. Its algorithm is fixed, so the same seed gives the
 * same numbers in every run and on every platform, as the Notes of
 * 4.9.1 recommend (D106). A seed is hashed by its value, as map keys
 * are (xp3MapHash64()), so 1, 1.0 and 1e0 seed alike and "1"
 * differently. Without a seed, the evaluation draws one when it first
 * needs it and keeps it, so that both calls in one evaluation give the
 * same generator, as the function is deterministic.
 *
 * The map a generator of state s gives has exactly three entries:
 *
 *   number   the first number of the stream from s, in [0, 1)
 *   next     the generator of the state after that number
 *   permute  a Fisher-Yates shuffle, driven by a second stream whose
 *            state is mixed from s, so that the generators of a chain
 *            permute differently
 *
 * next and permute are partial applications of the hidden functions
 * with the state fixed (xp3FuncBoundItem()), so they are anonymous and
 * have the arity 4.9.1 gives them; the state is eight bytes of
 * xs:hexBinary.
 *
 * SplitMix64 is the generator of Guy L. Steele Jr., Doug Lea and
 * Christine H. Flood, "Fast Splittable Pseudorandom Number Generators",
 * OOPSLA 2014, with its published constants; it is written here from
 * that description.
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <stdint.h>
#include <string.h>
#include <time.h>

#include <libxml/xmlmemory.h>
#include <libxml/xmlstring.h>

#include "private/xp3func.h"
#include "private/xp3funcitem.h"
#include "private/xp3map.h"
#include "private/xp3value.h"

/* What each number adds to the state: the odd integer nearest to
 * 2^64 divided by the golden ratio */
#define XP3_RANDOM_GAMMA 0x9E3779B97F4A7C15ULL

/* Mixed into the state of a generator to start the stream of its
 * permute function, so that it differs from the stream of numbers */
#define XP3_RANDOM_PERMUTE_KEY 0xD1B54A32D192ED03ULL

/* 2^53: a number is 53 random bits divided by it */
#define XP3_RANDOM_SCALE 9007199254740992.0

/* The state of a generator is this many bytes of xs:hexBinary */
#define XP3_RANDOM_STATE_SIZE 8

/* The mixing function of SplitMix64 */
static uint64_t
mix(uint64_t z) {
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return(z ^ (z >> 31));
}

/* The next number of a stream, as 64 bits, moving its state on */
static uint64_t
nextBits(uint64_t *state) {
    *state += XP3_RANDOM_GAMMA;
    return(mix(*state));
}

/*
 * A number from 0 to bound - 1, each equally likely: numbers of the
 * stream from 2^64 mod bound on are taken modulo bound, which covers a
 * whole number of multiples of bound, and the few below are drawn
 * again.
 */
static uint64_t
uniformBelow(uint64_t *state, uint64_t bound) {
    uint64_t threshold = (0 - bound) % bound;

    for (;;) {
        uint64_t bits = nextBits(state);

        if (bits >= threshold)
            return(bits % bound);
    }
}

/*
 * The seed of a call without one: drawn from the time, the processor
 * clock and addresses, as the seed of the hash tables of
 * fn:distinct-values is (xp3fnseq.c), so that it is likely to differ
 * from one evaluation to the next, as 4.9.1 recommends.
 */
static uint64_t
drawSeed(const xp3FuncCall *call, const xp3RandomSeed *seed) {
    uint64_t value = mix((uint64_t) time(NULL));

    value = mix(value ^ (uint64_t) clock());
    value = mix(value ^ (uint64_t) (uintptr_t) call);
    return(mix(value ^ (uint64_t) (uintptr_t) seed));
}

/* The state of a generator, from its xs:hexBinary, big-endian */
static uint64_t
stateOf(const xp3Value *value) {
    const unsigned char *bytes = value->u.single.u.atomic->u.bin.data;
    uint64_t state = 0;
    int i;

    for (i = 0; i < XP3_RANDOM_STATE_SIZE; i++)
        state = (state << 8) | bytes[i];
    return(state);
}

/* The xs:hexBinary of the state of a generator. Returns NULL after
 * recording NO_MEMORY. */
static xp3Value *
stateValue(xp3FuncCall *call, uint64_t state) {
    unsigned char bytes[XP3_RANDOM_STATE_SIZE];
    int i;

    for (i = XP3_RANDOM_STATE_SIZE - 1; i >= 0; i--) {
        bytes[i] = (unsigned char) (state & 0xFF);
        state >>= 8;
    }
    return(xp3FuncAtomic(call, xp3AtomicNewBinary(XP3_TYPE_HEX_BINARY,
                                                  bytes, sizeof(bytes))));
}

/*
 * The function item that calls a hidden function with the state fixed,
 * as a sequence. Returns NULL after recording an error.
 */
static xp3Value *
boundFunction(xp3FuncCall *call, xp3HiddenFunc id, uint64_t state) {
    xp3Value *fixed = stateValue(call, state);
    xp3FuncItem *func;
    xp3Value *value;

    if (fixed == NULL)
        return(NULL);
    func = xp3FuncBoundItem(call, xp3FuncHidden(id), fixed);
    xp3ValueUnref(fixed);
    if (func == NULL)
        return(NULL);
    value = xp3ValueSingle(xp3ItemFromFunction(func));
    if (value == NULL)
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
    return(value);
}

/*
 * Put the entry of a key into a map being built. Takes over the
 * reference to value, which may be NULL after a failure that is
 * recorded already. Returns 0, or -1 after recording an error.
 */
static int
putEntry(xp3FuncCall *call, xp3MapBuilder *builder, const char *key,
         xp3Value *value) {
    xp3MapWork work = { 0, 0 };
    xp3Atomic *name;
    xp3ErrCode err;
    int found;

    if (value == NULL)
        return(-1);
    name = xp3AtomicNewString(XP3_TYPE_STRING, BAD_CAST key, strlen(key));
    if (name == NULL) {
        xp3ValueUnref(value);
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    err = xp3MapBuilderPut(builder, name, value, XP3_MAP_KEEP, &found,
                           &work);
    if (err != XP3_ERR_OK) {
        xp3FuncMapError(call, err);
        return(-1);
    }
    return(xp3FuncMapWork(call, &work));
}

/*
 * The map of the generator of a state: its number, the generator of the
 * state after it, and its permute function. Returns NULL after
 * recording an error.
 */
static xp3Value *
generator(xp3FuncCall *call, uint64_t state) {
    uint64_t after = state;
    uint64_t bits = nextBits(&after);
    double number = (double) (bits >> 11) / XP3_RANDOM_SCALE;
    xp3MapBuilder builder;
    xp3Map *map;
    xp3Value *value;

    xp3FuncMapBuilderInit(call, &builder);
    value = xp3FuncAtomic(call, xp3AtomicNewDouble(number));
    if (putEntry(call, &builder, "number", value) < 0)
        goto error;
    value = boundFunction(call, XP3_HIDDEN_RANDOM_NEXT, after);
    if (putEntry(call, &builder, "next", value) < 0)
        goto error;
    value = boundFunction(call, XP3_HIDDEN_RANDOM_PERMUTE, state);
    if (putEntry(call, &builder, "permute", value) < 0)
        goto error;
    map = xp3MapBuilderFinish(&builder);
    if (map == NULL) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(NULL);
    }
    value = xp3ValueSingle(xp3ItemFromMap(map));
    if (value == NULL)
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
    return(value);

error:
    xp3MapBuilderClear(&builder);
    return(NULL);
}

/**
 * fn:random-number-generator#0 and #1 (F&O 3.1, 4.9.1): the map of a
 * generator whose state is the hash of the seed, a fixed function of
 * its value; without a seed, or with the empty sequence, the state is
 * the seed the evaluation drew when it first needed one.
 *
 * @param call   the call
 * @param args   none, or the seed, xs:anyAtomicType?
 * @param count  0 or 1
 * @returns a map(xs:string, item()), or NULL on error
 */
xp3Value *
xp3FnRandomNumberGenerator(xp3FuncCall *call, xp3Value **args, int count) {
    xp3RandomSeed *seed;
    uint64_t state;

    if ((count > 0) && (xp3ValueCount(args[0]) > 0)) {
        if (xp3MapHash64(args[0]->u.single.u.atomic, &state) < 0) {
            xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
            return(NULL);
        }
        return(generator(call, state));
    }
    seed = xp3FuncRandomSeed(call);
    if (!seed->drawn) {
        seed->value = drawSeed(call, seed);
        seed->drawn = 1;
    }
    return(generator(call, seed->value));
}

/**
 * The next function of a generator (F&O 3.1, 4.9.1), a hidden function
 * whose first argument its item fixes: the generator of the state after
 * the number of the generator it belongs to.
 *
 * @param call   the call
 * @param args   the state, xs:hexBinary
 * @param count  1
 * @returns a map(xs:string, item()), or NULL on error
 */
xp3Value *
xp3FnRandomNext(xp3FuncCall *call, xp3Value **args, int count) {
    (void) count;
    return(generator(call, stateOf(args[0])));
}

/**
 * The permute function of a generator (F&O 3.1, 4.9.1), a hidden
 * function whose first argument its item fixes: the items in an order
 * a Fisher-Yates shuffle gives, with every permutation equally likely,
 * from the stream whose state is mixed from the state of the generator.
 * Each item costs a step.
 *
 * @param call   the call
 * @param args   the state (xs:hexBinary) and the items (item()*)
 * @param count  2
 * @returns the items, or NULL on error
 */
xp3Value *
xp3FnRandomPermute(xp3FuncCall *call, xp3Value **args, int count) {
    uint64_t stream = mix(stateOf(args[0]) ^ XP3_RANDOM_PERMUTE_KEY);
    uint64_t items = xp3ValueCount(args[1]);
    xp3SeqBuilder builder;
    uint64_t i;

    (void) count;
    if (items <= 1)
        return(xp3ValueRef(args[1]));
    xp3FuncBuilderInit(call, &builder);
    if (items > (uint64_t) builder.max) {
        xp3FuncError(call, XP3_ERR_LIMIT, "a sequence would have more "
                     "than %lu items", (unsigned long) builder.max);
        return(NULL);
    }
    if (xp3FuncSteps(call, items) < 0)
        return(NULL);
    for (i = 0; i < items; i++) {
        xp3Item item;

        if (xp3ValueItemAt(args[1], i, &item) <= 0) {
            xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
            goto error;
        }
        if (xp3FuncBuilderAdd(call, &builder, item) < 0)
            goto error;
    }
    for (i = items - 1; i > 0; i--) {
        size_t j = (size_t) uniformBelow(&stream, i + 1);
        xp3Item swap = builder.items[i];

        builder.items[i] = builder.items[j];
        builder.items[j] = swap;
    }
    return(xp3FuncBuilderFinish(call, &builder));

error:
    xp3SeqBuilderClear(&builder);
    return(NULL);
}
