/*
 * xp3fnjson.c: fn:parse-json and fn:json-doc
 *
 * Implementations of the functions of F&O 3.1, 17.5.1 and 17.5.2,
 * https://www.w3.org/TR/2017/REC-xpath-functions-31-20170321/, bound
 * to their signatures in xp3func.c. Both read their options here and
 * parse with xp3JsonParse() (xp3json.c); fn:json-doc reads its
 * resource through the text resolver of the dynamic context
 * (xp3FuncTextResource(), xp3fndoc.c).
 *
 * The options follow the option conventions (1.5): an entry is found
 * by op:same-key, entries the function doesn't define are ignored, and
 * a value is converted to the option's type by the function conversion
 * rules (XPath 3.1, 3.1.5.2), as map:merge converts its own option.
 * The fallback option is coerced to function(xs:string) as xs:string
 * (3.1.5.3): its arity is checked when it is read, the rest when it is
 * called. Every option is converted before the combination of fallback
 * and escape is checked (FOJS0005). The escape option defaults to
 * false, as the examples of 17.5.1, QT3 and Saxon have it, where the
 * table of options says true (D94).
 *
 * Where the spec leaves the order of checks open (XPath 3.1, 2.3.4),
 * fn:parse-json returns the empty sequence for the empty sequence
 * without reading its options and reads them before it parses, and
 * fn:json-doc reads its resource before its options, as Saxon does
 * (D95).
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <string.h>

#include <libxml/xmlmemory.h>
#include <libxml/xmlstring.h>

#include "private/xp3error.h"
#include "private/xp3func.h"
#include "private/xp3funcitem.h"
#include "private/xp3json.h"
#include "private/xp3map.h"
#include "private/xp3ops.h"
#include "private/xp3types.h"
#include "private/xp3value.h"

/* The values of the duplicates option (F&O 3.1, 17.5.1), in the order
 * of xp3JsonDuplicates */
static const char *const xp3JsonDuplicatesValues[] = {
    "use-first", "use-last", "reject"
};

/*
 * Options
 */

/*
 * Find the value of an option by op:same-key (F&O 3.1, 1.5). Sets
 * *value to it with a reference, or to NULL if the map has no such
 * entry. Returns 0, or -1 after recording an error.
 */
static int
optionValue(xp3FuncCall *call, const xp3Map *options, const char *key,
            xp3Value **value) {
    xp3MapWork work = { 0, 0 };
    xp3Atomic *name;
    int found;

    *value = NULL;
    name = xp3AtomicNewString(XP3_TYPE_STRING, BAD_CAST key, strlen(key));
    if (name == NULL) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    found = xp3MapGet(options, name, value, &work);
    xp3AtomicUnref(name);
    if (found < 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    if (xp3FuncMapWork(call, &work) < 0) {
        xp3ValueUnref(*value);
        *value = NULL;
        return(-1);
    }
    return(0);
}

/*
 * The one atomic value of an option, atomized as the function
 * conversion rules atomize (XPath 3.1, 3.1.5.2), so that [true()] is
 * true(). Takes over value. Sets *item to the value with a reference.
 * Returns 0, or -1 after recording XPTY0004 for a value that isn't one
 * atomic value, or another error.
 */
static int
oneAtomic(xp3FuncCall *call, xp3Value *value, const char *key,
          const char *type, const char *name, xp3Item *item) {
    value = xp3FuncAtomize(call, value);
    if (value == NULL)
        return(-1);
    if (xp3ValueCount(value) != 1) {
        xp3FuncError(call, XP3_ERR_XPTY0004, "the %s option of %s is not "
                     "one %s", key, name, type);
        xp3ValueUnref(value);
        return(-1);
    }
    if (xp3ValueItemAt(value, 0, item) <= 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        xp3ValueUnref(value);
        return(-1);
    }
    xp3ValueUnref(value);
    return(0);
}

/*
 * Read an option of type xs:boolean: an xs:boolean, or an
 * xs:untypedAtomic cast to one (FORG0001 if it can't be); anything else
 * is XPTY0004. Leaves *result as it is if the option is absent.
 * Returns 0, or -1 after recording an error.
 */
static int
booleanOption(xp3FuncCall *call, const xp3Map *options, const char *key,
              const char *name, int *result) {
    xp3Value *value;
    xp3Atomic *cast;
    xp3Item item;
    xp3TypeId type;
    xp3ErrCode err;

    if (optionValue(call, options, key, &value) < 0)
        return(-1);
    if (value == NULL)
        return(0);
    if (oneAtomic(call, value, key, "xs:boolean", name, &item) < 0)
        return(-1);
    type = item.u.atomic->type;
    if (type == XP3_TYPE_BOOLEAN) {
        *result = item.u.atomic->u.boolean;
        xp3ItemUnref(item);
        return(0);
    }
    if (type != XP3_TYPE_UNTYPED_ATOMIC) {
        xp3FuncError(call, XP3_ERR_XPTY0004, "the %s option of %s is an "
                     "xs:%s, not an xs:boolean", key, name,
                     (const char *) xp3TypeLocalName(type));
        xp3ItemUnref(item);
        return(-1);
    }
    err = xp3CastAtomic(item.u.atomic, XP3_TYPE_BOOLEAN, &cast);
    if (err == XP3_ERR_NO_MEMORY) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
    } else if (err != XP3_ERR_OK) {
        xp3FuncError(call, err, "the %s option of %s, \"%.40s\", can't be "
                     "cast to xs:boolean", key, name,
                     (const char *) item.u.atomic->u.str);
    } else {
        *result = cast->u.boolean;
        xp3AtomicUnref(cast);
    }
    xp3ItemUnref(item);
    return((err == XP3_ERR_OK) ? 0 : -1);
}

/*
 * Read the duplicates option: one xs:string by the function conversion
 * rules, which accept an xs:untypedAtomic or an xs:anyURI too
 * (XPTY0004 otherwise), and then one of its three values exactly
 * (FOJS0005). Returns 0, or -1 after recording an error.
 */
static int
duplicatesOption(xp3FuncCall *call, const xp3Map *options,
                 const char *name, xp3JsonDuplicates *result) {
    xp3Value *value;
    const xmlChar *text;
    xp3Item item;
    xp3TypeId type;
    size_t i;

    if (optionValue(call, options, "duplicates", &value) < 0)
        return(-1);
    if (value == NULL)
        return(0);
    if (oneAtomic(call, value, "duplicates", "xs:string", name,
                  &item) < 0)
        return(-1);
    type = item.u.atomic->type;
    if (!xp3TypeDerivesFrom(type, XP3_TYPE_STRING) &&
        (type != XP3_TYPE_ANY_URI) && (type != XP3_TYPE_UNTYPED_ATOMIC)) {
        xp3FuncError(call, XP3_ERR_XPTY0004, "the duplicates option of %s "
                     "is an xs:%s, not an xs:string", name,
                     (const char *) xp3TypeLocalName(type));
        xp3ItemUnref(item);
        return(-1);
    }
    text = item.u.atomic->u.str;
    for (i = 0; i < sizeof(xp3JsonDuplicatesValues) /
                    sizeof(xp3JsonDuplicatesValues[0]); i++) {
        if (xmlStrEqual(text, BAD_CAST xp3JsonDuplicatesValues[i])) {
            *result = (xp3JsonDuplicates) i;
            xp3ItemUnref(item);
            return(0);
        }
    }
    xp3FuncError(call, XP3_ERR_FOJS0005, "the duplicates option of %s is "
                 "\"%.40s\", not use-first, use-last or reject", name,
                 (const char *) text);
    xp3ItemUnref(item);
    return(-1);
}

/*
 * Read the fallback option: one function item, a map or an array
 * included (its function item), of arity 1 (XPTY0004 otherwise), for
 * the coercion to
 * function(xs:string) as xs:string (XPath 3.1, 3.1.5.3). Sets *result
 * to the item with a reference, or leaves it NULL if the option is
 * absent. Returns 0, or -1 after recording an error.
 */
static int
fallbackOption(xp3FuncCall *call, const xp3Map *options, const char *name,
               xp3FuncItem **result) {
    xp3FuncItem *func;
    xp3Value *value;
    xp3Item item;
    int isFunction;

    if (optionValue(call, options, "fallback", &value) < 0)
        return(-1);
    if (value == NULL)
        return(0);
    if (xp3ValueCount(value) != 1) {
        xp3FuncError(call, XP3_ERR_XPTY0004, "the fallback option of %s "
                     "is not one function item", name);
        xp3ValueUnref(value);
        return(-1);
    }
    if (xp3ValueItemAt(value, 0, &item) <= 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        xp3ValueUnref(value);
        return(-1);
    }
    isFunction = (item.kind == XP3_ITEM_FUNCTION) ||
                 (item.kind == XP3_ITEM_MAP) ||
                 (item.kind == XP3_ITEM_ARRAY);
    xp3ItemUnref(item);
    if (!isFunction) {
        xp3FuncError(call, XP3_ERR_XPTY0004, "the fallback option of %s "
                     "is not a function item", name);
        xp3ValueUnref(value);
        return(-1);
    }
    func = xp3FuncFunctionArg(call, value, 2, -1,
                              "function(xs:string) as xs:string");
    xp3ValueUnref(value);
    if (func == NULL)
        return(-1);
    if (func->arity != 1) {
        xp3FuncError(call, XP3_ERR_XPTY0004, "the fallback option of %s "
                     "is a function of arity %d, where function(xs:string) "
                     "as xs:string is expected", name, func->arity);
        xp3FuncItemUnref(func);
        return(-1);
    }
    *result = func;
    return(0);
}

/*
 * Read the options of fn:parse-json or fn:json-doc from the second
 * argument, if there is one, in the order of the table of 17.5.1, then
 * check that fallback doesn't come with escape true (FOJS0005). The
 * caller releases the fallback function with releaseOptions().
 * Returns 0, or -1 after recording an error.
 */
static int
readOptions(xp3FuncCall *call, xp3Value **args, int count,
            const char *name, xp3JsonOptions *options) {
    const xp3Map *map;

    memset(options, 0, sizeof(*options));
    options->duplicates = XP3_JSON_USE_FIRST;
    if (count < 2)
        return(0);
    map = args[1]->u.single.u.map;
    if (booleanOption(call, map, "liberal", name, &options->liberal) < 0)
        return(-1);
    if (duplicatesOption(call, map, name, &options->duplicates) < 0)
        return(-1);
    if (booleanOption(call, map, "escape", name, &options->escape) < 0)
        return(-1);
    if (fallbackOption(call, map, name, &options->fallback) < 0)
        return(-1);
    if ((options->fallback != NULL) && options->escape) {
        xp3FuncError(call, XP3_ERR_FOJS0005, "%s can't have a fallback "
                     "function with escape true", name);
        xp3FuncItemUnref(options->fallback);
        options->fallback = NULL;
        return(-1);
    }
    return(0);
}

static void
releaseOptions(xp3JsonOptions *options) {
    if (options->fallback != NULL)
        xp3FuncItemUnref(options->fallback);
    options->fallback = NULL;
}

/*
 * The functions
 */

/**
 * fn:parse-json#1 and #2 (F&O 3.1, 17.5.1): the value of a JSON text,
 * as xp3JsonParse() makes it. The empty sequence gives the empty
 * sequence, before the options are read. Errors: XPTY0004 and FORG0001
 * for option values that don't convert, FOJS0005 for a duplicates
 * value it doesn't define and for fallback with escape true, then the
 * errors of the parser.
 *
 * @param call   the call
 * @param args   the text, xs:string?, and the options, map(*)
 * @param count  1 or 2
 * @returns the value, or NULL on error
 */
xp3Value *
xp3FnParseJson(xp3FuncCall *call, xp3Value **args, int count) {
    xp3JsonOptions options;
    const xmlChar *text;
    xp3Value *result;

    if (xp3ValueCount(args[0]) == 0)
        return(xp3ValueEmpty());
    if (readOptions(call, args, count, "fn:parse-json", &options) < 0)
        return(NULL);
    text = xp3FuncString(args[0]);
    result = xp3JsonParse(call, text, strlen((const char *) text),
                          &options, "fn:parse-json");
    releaseOptions(&options);
    return(result);
}

/**
 * fn:json-doc#1 and #2 (F&O 3.1, 17.5.2): the value of the JSON text of
 * a resource, read as fn:unparsed-text reads it (14.6.5) through the
 * text resolver of the dynamic context and decoded as UTF-8, UTF-16 or
 * UTF-32, then parsed as fn:parse-json parses, with each character XML
 * doesn't allow in a string read as if it were its escape. The empty
 * sequence gives the empty sequence. Errors: FOUT1170 and FOUT1190 for
 * the resource, then those of fn:parse-json.
 *
 * @param call   the call
 * @param args   the URI, xs:string?, and the options, map(*)
 * @param count  1 or 2
 * @returns the value, or NULL on error
 */
xp3Value *
xp3FnJsonDoc(xp3FuncCall *call, xp3Value **args, int count) {
    xp3JsonOptions options;
    const xmlChar *text;
    size_t len;
    xp3Value *result;

    if (xp3ValueCount(args[0]) == 0)
        return(xp3ValueEmpty());
    if (xp3FuncTextResource(call, xp3FuncString(args[0]), &text, &len) < 0)
        return(NULL);
    if (readOptions(call, args, count, "fn:json-doc", &options) < 0)
        return(NULL);
    options.rawNonXml = 1;
    if (text == NULL)
        text = BAD_CAST "";
    result = xp3JsonParse(call, text, len, &options, "fn:json-doc");
    releaseOptions(&options);
    return(result);
}
