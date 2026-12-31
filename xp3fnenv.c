/*
 * xp3fnenv.c: fn:environment-variable and
 * fn:available-environment-variables
 *
 * Implementations of the functions of F&O 3.1, 14.6.8 and 14.6.9,
 * https://www.w3.org/TR/2017/REC-xpath-functions-31-20170321/, bound
 * to their signatures in xp3func.c, and the list of environment
 * variables of the dynamic context they read.
 *
 * The library never reads the environment of the process: the
 * environment variables of the dynamic context (XPath 3.1, 2.1.2) are
 * the list the application sets with xp3SetEnvironment(), none by
 * default, as 2.1.2 allows and 14.6.8 recommends for expressions from
 * untrusted sources (D105). The list is copied when it is set and
 * never changes afterwards; each evaluation holds the list it started
 * with, so both functions give the same answers for its whole length.
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <stdint.h>
#include <string.h>

#include <libxml/hash.h>
#include <libxml/xmlmemory.h>
#include <libxml/xmlstring.h>

#include "private/xp3chars.h"
#include "private/xp3context.h"
#include "private/xp3func.h"
#include "private/xp3value.h"

/*
 * The list
 */

struct _xp3Environment {
    int refs;
    size_t count;
    xmlChar **names;            /* count of them, in the order of the
                                 * list */
    xmlHashTablePtr values;     /* name -> its value (xmlChar *) */
};

static void
freeValue(void *payload, const xmlChar *name) {
    (void) name;
    xmlFree(payload);
}

static void
freeEnvironment(xp3Environment *list) {
    size_t i;

    for (i = 0; i < list->count; i++)
        xmlFree(list->names[i]);
    xmlFree(list->names);
    xmlHashFree(list->values, freeValue);
    xmlFree(list);
}

/*
 * Add an entry "NAME=VALUE" to a list being made, unless it has no
 * '=' after its first character or its name is in the list already.
 * Returns 0, or -1 if memory allocation failed.
 */
static int
addEntry(xp3Environment *list, const char *entry) {
    const char *equals = NULL;
    xmlChar *name;
    xmlChar *value;

    if (entry[0] != 0)
        equals = strchr(entry + 1, '=');
    if (equals == NULL)
        return(0);
    name = xmlStrndup(BAD_CAST entry, (int) (equals - entry));
    if (name == NULL)
        return(-1);
    if (xmlHashLookup(list->values, name) != NULL) {
        xmlFree(name);
        return(0);
    }
    value = xmlStrdup(BAD_CAST equals + 1);
    if (value == NULL) {
        xmlFree(name);
        return(-1);
    }
    if (xmlHashAddEntry(list->values, name, value) < 0) {
        xmlFree(value);
        xmlFree(name);
        return(-1);
    }
    list->names[list->count++] = name;
    return(0);
}

/**
 * Make a list of environment variables from an array of "NAME=VALUE"
 * strings, as xp3SetEnvironment() describes: entries without '=' after
 * their first character, and later entries with the name of an earlier
 * one, are skipped. The strings are copied. Names compare by their
 * bytes, which for UTF-8 is by code point.
 *
 * @param env   a NULL-terminated array of strings
 * @param list  set to the list, with one reference
 * @returns 0, or -1 if an entry isn't UTF-8, an entry is longer than
 *          libxml2's strings may be, or memory allocation failed
 */
int
xp3EnvironmentNew(const char *const *env, xp3Environment **list) {
    xp3Environment *made;
    size_t count;
    size_t i;

    *list = NULL;
    for (count = 0; env[count] != NULL; count++) {
        size_t len = strlen(env[count]);

        if ((len > XP3_STRING_MAX) ||
            !xp3IsValidUTF8(BAD_CAST env[count], len))
            return(-1);
    }
    if (count > SIZE_MAX / sizeof(xmlChar *))
        return(-1);

    made = xmlMalloc(sizeof(*made));
    if (made == NULL)
        return(-1);
    memset(made, 0, sizeof(*made));
    made->refs = 1;
    made->values = xp3HashCreate();
    if (count > 0)
        made->names = xmlMalloc(count * sizeof(xmlChar *));
    if ((made->values == NULL) || ((count > 0) && (made->names == NULL))) {
        freeEnvironment(made);
        return(-1);
    }
    for (i = 0; i < count; i++) {
        if (addEntry(made, env[i]) < 0) {
            freeEnvironment(made);
            return(-1);
        }
    }
    *list = made;
    return(0);
}

/**
 * Add a reference to a list of environment variables.
 *
 * @param list  the list
 * @returns list
 */
xp3Environment *
xp3EnvironmentRef(xp3Environment *list) {
    list->refs++;
    return(list);
}

/**
 * Release a reference to a list of environment variables, freeing it
 * with the last. NULL is ignored.
 *
 * @param list  the list
 */
void
xp3EnvironmentUnref(xp3Environment *list) {
    if ((list == NULL) || (--list->refs > 0))
        return;
    freeEnvironment(list);
}

/*
 * The functions
 */

/**
 * fn:environment-variable#1 (F&O 3.1, 14.6.8): the value of the
 * environment variable with the name given, compared by code point, or
 * the empty sequence if the list has none, or there is no list.
 *
 * @param call   the call
 * @param args   the name, xs:string
 * @param count  1
 * @returns an xs:string or the empty sequence, or NULL on error
 */
xp3Value *
xp3FnEnvironmentVariable(xp3FuncCall *call, xp3Value **args, int count) {
    const xp3Environment *list = xp3FuncEnvironment(call);
    const xmlChar *name = xp3FuncString(args[0]);
    const xmlChar *value;
    size_t len;

    (void) count;
    if (xp3FuncBytes(call, strlen((const char *) name)) < 0)
        return(NULL);
    if (list == NULL)
        return(xp3ValueEmpty());
    value = xmlHashLookup(list->values, name);
    if (value == NULL)
        return(xp3ValueEmpty());
    len = strlen((const char *) value);
    if (xp3FuncBytes(call, len) < 0)
        return(NULL);
    return(xp3FuncAtomic(call, xp3AtomicNewString(XP3_TYPE_STRING, value,
                                                  len)));
}

/**
 * fn:available-environment-variables#0 (F&O 3.1, 14.6.9): the names of
 * the environment variables, in the order of the list
 * xp3SetEnvironment() was given, without duplicates; the empty
 * sequence if there is no list. Each name costs a step.
 *
 * @param call   the call
 * @param args   none
 * @param count  0
 * @returns the xs:string names, or NULL on error
 */
xp3Value *
xp3FnAvailableEnvironmentVariables(xp3FuncCall *call, xp3Value **args,
                                   int count) {
    const xp3Environment *list = xp3FuncEnvironment(call);
    xp3SeqBuilder builder;
    size_t i;

    (void) args;
    (void) count;
    if (list == NULL)
        return(xp3ValueEmpty());
    xp3FuncBuilderInit(call, &builder);
    for (i = 0; i < list->count; i++) {
        const xmlChar *name = list->names[i];
        size_t len = strlen((const char *) name);
        xp3Atomic *atomic;

        if ((xp3FuncSteps(call, 1) < 0) || (xp3FuncBytes(call, len) < 0))
            goto error;
        atomic = xp3AtomicNewString(XP3_TYPE_STRING, name, len);
        if (atomic == NULL) {
            xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
            goto error;
        }
        if (xp3FuncBuilderAdd(call, &builder, xp3ItemFromAtomic(atomic)) < 0)
            goto error;
    }
    return(xp3FuncBuilderFinish(call, &builder));

error:
    xp3SeqBuilderClear(&builder);
    return(NULL);
}
