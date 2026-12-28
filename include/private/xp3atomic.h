/**
 * @file
 *
 * @brief Reference counts shared between threads (internal)
 *
 * @copyright Copyright (C) 2026 Antonio Nešić (nesic.antonio@gmail.com).
 * See COPYING for the status of this software.
 *
 * @author Antonio Nešić (nesic.antonio@gmail.com)
 */

#ifndef XP3_XP3ATOMIC_H
#define XP3_XP3ATOMIC_H

#include <libxml/threads.h>

/*
 * The count of a compiled expression, which function items made by
 * evaluations on several threads hold references to (doc/DESIGN.md
 * 4.1). Values keep plain counts. The count is changed with the
 * compiler's atomic operations: the __atomic builtins of GCC and
 * Clang, the Interlocked functions of MSVC. Other compilers get a
 * mutex of libxml2 around a plain count.
 */
#if defined(__GNUC__) && defined(__ATOMIC_ACQ_REL)
  #define XP3_ATOMIC_BUILTINS
#elif defined(_MSC_VER)
  #define XP3_ATOMIC_INTERLOCKED
#endif

typedef struct {
#if defined(XP3_ATOMIC_BUILTINS)
    int value;
#elif defined(XP3_ATOMIC_INTERLOCKED)
    volatile long value;
#else
    int value;
    xmlMutexPtr mutex;
#endif
} xp3SharedCount;

int
xp3SharedCountInit(xp3SharedCount *count);

void
xp3SharedCountIncrement(xp3SharedCount *count);

int
xp3SharedCountDecrement(xp3SharedCount *count);

void
xp3SharedCountFree(xp3SharedCount *count);

#endif /* XP3_XP3ATOMIC_H */
