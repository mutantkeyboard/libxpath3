/*
 * xp3atomic.c: reference counts shared between threads
 *
 * See xp3atomic.h for which operations each compiler gets.
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <libxml/threads.h>

#include "private/xp3atomic.h"

#if defined(XP3_ATOMIC_INTERLOCKED)
  #include <intrin.h>
#endif

/**
 * Start a count at 1.
 *
 * @param count  the count
 * @returns 0, or -1 if memory allocation failed
 */
int
xp3SharedCountInit(xp3SharedCount *count) {
    count->value = 1;
#if !defined(XP3_ATOMIC_BUILTINS) && !defined(XP3_ATOMIC_INTERLOCKED)
    count->mutex = xmlNewMutex();
    if (count->mutex == NULL)
        return(-1);
#endif
    return(0);
}

/**
 * Add one to a count.
 *
 * @param count  the count
 */
void
xp3SharedCountIncrement(xp3SharedCount *count) {
#if defined(XP3_ATOMIC_BUILTINS)
    /* The caller holds a reference already, so nothing is ordered */
    __atomic_add_fetch(&count->value, 1, __ATOMIC_RELAXED);
#elif defined(XP3_ATOMIC_INTERLOCKED)
    _InterlockedIncrement(&count->value);
#else
    xmlMutexLock(count->mutex);
    count->value++;
    xmlMutexUnlock(count->mutex);
#endif
}

/**
 * Take one from a count. What the last reference frees must see every
 * write made through the other references, so this orders both ways.
 *
 * @param count  the count
 * @returns 1 if the count is now 0, otherwise 0
 */
int
xp3SharedCountDecrement(xp3SharedCount *count) {
#if defined(XP3_ATOMIC_BUILTINS)
    return(__atomic_sub_fetch(&count->value, 1, __ATOMIC_ACQ_REL) == 0);
#elif defined(XP3_ATOMIC_INTERLOCKED)
    return(_InterlockedDecrement(&count->value) == 0);
#else
    int value;

    xmlMutexLock(count->mutex);
    value = --count->value;
    xmlMutexUnlock(count->mutex);
    return(value == 0);
#endif
}

/**
 * Release what a count needs besides its value, once it is 0.
 *
 * @param count  the count
 */
void
xp3SharedCountFree(xp3SharedCount *count) {
#if !defined(XP3_ATOMIC_BUILTINS) && !defined(XP3_ATOMIC_INTERLOCKED)
    xmlFreeMutex(count->mutex);
    count->mutex = NULL;
#else
    (void) count;
#endif
}
