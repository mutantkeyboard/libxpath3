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

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <libxml/tree.h>
#include <libxml/xmlmemory.h>
#include <libxml/xmlstring.h>

#include "private/xp3chars.h"
#include "private/xp3error.h"
#include "private/xp3func.h"
#include "private/xp3funcitem.h"
#include "private/xp3json.h"
#include "private/xp3map.h"
#include "private/xp3nodes.h"
#include "private/xp3ops.h"
#include "private/xp3tree.h"
#include "private/xp3types.h"
#include "private/xp3value.h"

/* A value of the duplicates option */
typedef struct {
    const char *name;
    xp3JsonDuplicates value;
} xp3DuplicatesValue;

/* The values of the duplicates option of fn:parse-json and fn:json-doc
 * (F&O 3.1, 17.5.1), then of fn:json-to-xml (17.5.3), each list ended
 * by NULL */
static const xp3DuplicatesValue xp3ParseJsonDuplicates[] = {
    { "use-first", XP3_JSON_USE_FIRST },
    { "use-last", XP3_JSON_USE_LAST },
    { "reject", XP3_JSON_REJECT },
    { NULL, XP3_JSON_USE_FIRST }
};

static const xp3DuplicatesValue xp3JsonToXmlDuplicates[] = {
    { "reject", XP3_JSON_REJECT },
    { "use-first", XP3_JSON_USE_FIRST },
    { "retain", XP3_JSON_RETAIN },
    { NULL, XP3_JSON_USE_FIRST }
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
 * (XPTY0004 otherwise), and then one of the values the function
 * defines exactly (FOJS0005); allowed lists them for the message.
 * Returns 0, or -1 after recording an error.
 */
static int
duplicatesOption(xp3FuncCall *call, const xp3Map *options,
                 const char *name, const xp3DuplicatesValue *values,
                 const char *allowed, xp3JsonDuplicates *result) {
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
    for (i = 0; values[i].name != NULL; i++) {
        if (xmlStrEqual(text, BAD_CAST values[i].name)) {
            *result = values[i].value;
            xp3ItemUnref(item);
            return(0);
        }
    }
    xp3FuncError(call, XP3_ERR_FOJS0005, "the duplicates option of %s is "
                 "\"%.40s\", not %s", name, (const char *) text, allowed);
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

static void
releaseOptions(xp3JsonOptions *options) {
    if (options->fallback != NULL)
        xp3FuncItemUnref(options->fallback);
    options->fallback = NULL;
}

/* Raise FOJS0005 for a fallback function with escape true, and release
 * it then. Returns 0, or -1 after recording the error. */
static int
checkFallback(xp3FuncCall *call, const char *name,
              xp3JsonOptions *options) {
    if ((options->fallback == NULL) || !options->escape)
        return(0);
    xp3FuncError(call, XP3_ERR_FOJS0005, "%s can't have a fallback "
                 "function with escape true", name);
    releaseOptions(options);
    return(-1);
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
    if (duplicatesOption(call, map, name, xp3ParseJsonDuplicates,
                         "use-first, use-last or reject",
                         &options->duplicates) < 0)
        return(-1);
    if (booleanOption(call, map, "escape", name, &options->escape) < 0)
        return(-1);
    if (fallbackOption(call, map, name, &options->fallback) < 0)
        return(-1);
    return(checkFallback(call, name, options));
}

/*
 * Read the options of fn:json-to-xml from the second argument, if
 * there is one, in the order of the table of 17.5.3. Then raise
 * FOJS0004 for validate true, since the library is not schema-aware,
 * and FOJS0005 for fallback with escape true (D100). Duplicates
 * defaults to retain, as validate is false. The caller releases the
 * fallback function with releaseOptions(). Returns 0, or -1 after
 * recording an error.
 */
static int
readXmlOptions(xp3FuncCall *call, xp3Value **args, int count,
               xp3JsonOptions *options) {
    const char *name = "fn:json-to-xml";
    const xp3Map *map;
    int validate = 0;

    memset(options, 0, sizeof(*options));
    options->duplicates = XP3_JSON_RETAIN;
    if (count < 2)
        return(0);
    map = args[1]->u.single.u.map;
    if (booleanOption(call, map, "liberal", name, &options->liberal) < 0)
        return(-1);
    if (duplicatesOption(call, map, name, xp3JsonToXmlDuplicates,
                         "reject, use-first or retain",
                         &options->duplicates) < 0)
        return(-1);
    if (booleanOption(call, map, "validate", name, &validate) < 0)
        return(-1);
    if (booleanOption(call, map, "escape", name, &options->escape) < 0)
        return(-1);
    if (fallbackOption(call, map, name, &options->fallback) < 0)
        return(-1);
    if (validate) {
        xp3FuncError(call, XP3_ERR_FOJS0004, "%s can't validate: the "
                     "library is not schema-aware", name);
        releaseOptions(options);
        return(-1);
    }
    return(checkFallback(call, name, options));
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

/**
 * fn:json-to-xml#1 and #2 (F&O 3.1, 17.5.3): the XML representation of
 * a JSON text (17.4.2), in a new document whose only child is the
 * element of the outermost value, as xp3JsonParseXml() builds it. The
 * document's base URI is the static base URI, and its document URI is
 * absent (doc/DESIGN.md 4.6). The empty sequence gives the empty
 * sequence, before the options are read. Errors: XPTY0004 and FORG0001
 * for option values that don't convert, FOJS0005 for a duplicates
 * value it doesn't define, FOJS0004 for validate true, FOJS0005 for
 * fallback with escape true, then the errors of the parser.
 *
 * @param call   the call
 * @param args   the text, xs:string?, and the options, map(*)
 * @param count  1 or 2
 * @returns the document node, or NULL on error
 */
xp3Value *
xp3FnJsonToXml(xp3FuncCall *call, xp3Value **args, int count) {
    xp3JsonOptions options;
    const xmlChar *text;
    xp3Tree *tree;
    xp3Value *result;
    int ret;

    if (xp3ValueCount(args[0]) == 0)
        return(xp3ValueEmpty());
    if (readXmlOptions(call, args, count, &options) < 0)
        return(NULL);
    /* The evaluation holds the tree and frees it on an error */
    tree = xp3FuncNewTree(call, NULL);
    if (tree == NULL) {
        releaseOptions(&options);
        return(NULL);
    }
    text = xp3FuncString(args[0]);
    ret = xp3JsonParseXml(call, text, strlen((const char *) text),
                          &options, tree->doc);
    releaseOptions(&options);
    if (ret < 0)
        return(NULL);
    result = xp3ValueSingle(xp3ItemFromNode((xmlNodePtr) tree->doc));
    if (result == NULL)
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
    return(result);
}

/*
 * fn:xml-to-json
 */

/* The elements of the XML representation of JSON (F&O 3.1, 17.4.2),
 * in the order of xp3JsonElementNames */
typedef enum {
    XP3_JSON_MAP = 0,
    XP3_JSON_ARRAY,
    XP3_JSON_STRING,
    XP3_JSON_NUMBER,
    XP3_JSON_BOOLEAN,
    XP3_JSON_NULL
} xp3JsonElement;

static const char *const xp3JsonElementNames[] = {
    "map", "array", "string", "number", "boolean", "null"
};

/* Where an element is: what decides its attributes (schema C.2) */
typedef enum {
    XP3_JSON_IN_TOP = 0,        /* the input: key and escaped-key are
                                 * ignored */
    XP3_JSON_IN_ARRAY,          /* no key */
    XP3_JSON_IN_MAP             /* a key, and maybe escaped-key */
} xp3JsonPlace;

/* A map or array element being written */
typedef struct {
    xmlNodePtr element;
    xmlNodePtr child;           /* the child read last, or NULL */
    int isMap;
    size_t members;             /* the members written so far */
} xp3JsonOutFrame;

typedef struct {
    xp3FuncCall *call;
    int indent;
    xp3StrBuf out;
    xp3JsonOutFrame *frames;    /* the open maps and arrays, the
                                 * innermost last */
    size_t depth;
    size_t cap;
} xp3JsonWriter;

/* A normalized key of a map, for finding duplicates */
typedef struct {
    xmlChar *str;
    size_t len;
} xp3JsonKey;

/* Record FOJS0006 for input that is not the XML representation of
 * JSON. Returns -1. */
static int
invalidInput(xp3JsonWriter *w, const char *what) {
    xp3FuncError(w->call, XP3_ERR_FOJS0006, "the input of fn:xml-to-json "
                 "is not the XML representation of JSON: %s", what);
    return(-1);
}

static int
put(xp3JsonWriter *w, const char *text) {
    return(xp3StrBufAppend(w->call, &w->out, BAD_CAST text, strlen(text)));
}

/* With indent, a newline and a space per level (D100) */
static int
putNewline(xp3JsonWriter *w, size_t level) {
    size_t i;

    if (!w->indent)
        return(0);
    if (put(w, "\n") < 0)
        return(-1);
    for (i = 0; i < level; i++) {
        if (put(w, " ") < 0)
            return(-1);
    }
    return(0);
}

/* With indent, a space */
static int
putSpace(xp3JsonWriter *w) {
    if (!w->indent)
        return(0);
    return(put(w, " "));
}

static int
isXmlSpace(xmlChar c) {
    return((c == ' ') || (c == '\t') || (c == '\n') || (c == '\r'));
}

/*
 * The value of xs:boolean(s) (F&O 3.1, 19.2): true or 1, false or 0,
 * with whitespace around it. Returns 1, 0, or -1 for any other string.
 */
static int
parseBoolean(const xmlChar *s) {
    size_t start = 0;
    size_t end = strlen((const char *) s);
    size_t len;

    while ((start < end) && isXmlSpace(s[start]))
        start++;
    while ((end > start) && isXmlSpace(s[end - 1]))
        end--;
    len = end - start;
    if (((len == 4) && (memcmp(s + start, "true", 4) == 0)) ||
        ((len == 1) && (s[start] == '1')))
        return(1);
    if (((len == 5) && (memcmp(s + start, "false", 5) == 0)) ||
        ((len == 1) && (s[start] == '0')))
        return(0);
    return(-1);
}

/* The string value of a node, to free. Returns it, or NULL after
 * recording an error. */
static xmlChar *
nodeString(xp3JsonWriter *w, xmlNodePtr node, size_t *len) {
    xmlChar *value;
    xp3ErrCode err = xp3NodeStringValue(node, &value, len);

    if (err == XP3_ERR_OK)
        return(value);
    if (err == XP3_ERR_NO_MEMORY)
        xp3FuncError(w->call, XP3_ERR_NO_MEMORY, NULL);
    else
        xp3FuncError(w->call, err, "a string in the input of "
                     "fn:xml-to-json is too long");
    return(NULL);
}

/* The attribute of an element with a name in no namespace, or NULL.
 * Unlike xmlHasNsProp(), never a default from the DTD. */
static xmlNodePtr
findAttribute(xmlNodePtr element, const char *name) {
    xmlAttrPtr attr;

    for (attr = element->properties; attr != NULL; attr = attr->next) {
        if ((attr->ns == NULL) && xmlStrEqual(attr->name, BAD_CAST name))
            return((xmlNodePtr) attr);
    }
    return(NULL);
}

/*
 * The value of an xs:boolean attribute, escaped or escaped-key: false
 * if it is absent. Sets *value. Returns 0, or -1 after recording
 * FOJS0006 for a value that is not an xs:boolean, or another error.
 */
static int
booleanAttribute(xp3JsonWriter *w, xmlNodePtr element, const char *name,
                 int *value) {
    xmlNodePtr attr = findAttribute(element, name);
    xmlChar *text;

    *value = 0;
    if (attr == NULL)
        return(0);
    text = nodeString(w, attr, NULL);
    if (text == NULL)
        return(-1);
    *value = parseBoolean(text);
    xmlFree(text);
    if (*value < 0)
        return(invalidInput(w, "an escaped or escaped-key attribute is "
                            "not an xs:boolean"));
    return(0);
}

/*
 * Check the attributes of an element as schema C.2 has them, after
 * those in other namespaces than fn are stripped (17.5.4): an
 * attribute in the fn namespace is invalid, escaped is only allowed
 * on string, key and escaped-key only in a map, where key is
 * required, and are ignored on the input element itself. Returns 0,
 * or -1 after recording an error.
 */
static int
checkAttributes(xp3JsonWriter *w, xmlNodePtr element, xp3JsonElement kind,
                xp3JsonPlace place) {
    xmlAttrPtr attr;
    int value;

    for (attr = element->properties; attr != NULL; attr = attr->next) {
        const xmlChar *name = attr->name;
        int isKey;

        if ((attr->ns != NULL) &&
            !xmlStrEqual(attr->ns->href, BAD_CAST XP3_TREE_FN_NS))
            continue;
        if (attr->ns != NULL)
            return(invalidInput(w, "an attribute in the fn namespace"));
        isKey = xmlStrEqual(name, BAD_CAST "key") ||
                xmlStrEqual(name, BAD_CAST "escaped-key");
        if (isKey && (place == XP3_JSON_IN_TOP))
            continue;
        if (isKey && (place == XP3_JSON_IN_MAP))
            continue;
        if (isKey)
            return(invalidInput(w, "a key on a member of an array"));
        if (!xmlStrEqual(name, BAD_CAST "escaped") ||
            (kind != XP3_JSON_STRING))
            return(invalidInput(w, "an attribute the schema doesn't "
                                "allow"));
    }
    if (booleanAttribute(w, element, "escaped", &value) < 0)
        return(-1);
    if (place != XP3_JSON_IN_MAP)
        return(0);
    if (findAttribute(element, "key") == NULL)
        return(invalidInput(w, "a member of a map without a key"));
    return(booleanAttribute(w, element, "escaped-key", &value));
}

/* The kind of an element of the XML representation of JSON. Returns
 * it, or -1 after recording FOJS0006 for any other node. */
static int
elementKind(xp3JsonWriter *w, xmlNodePtr node) {
    const xmlChar *uri;
    int i;

    if (xp3NodeGetKind(node) != XP3_NODE_ELEMENT)
        return(invalidInput(w, "a node other than an element"));
    uri = xp3NodeNamespaceUri(node);
    if ((uri != NULL) && xmlStrEqual(uri, BAD_CAST XP3_TREE_FN_NS)) {
        for (i = 0; i <= XP3_JSON_NULL; i++) {
            if (xmlStrEqual(node->name, BAD_CAST xp3JsonElementNames[i]))
                return(i);
        }
    }
    return(invalidInput(w, "an element other than map, array, string, "
                        "number, boolean and null in the fn namespace"));
}

/*
 * Escapes
 */

static int
isHexDigit(xmlChar c) {
    return(((c >= '0') && (c <= '9')) || ((c >= 'a') && (c <= 'f')) ||
           ((c >= 'A') && (c <= 'F')));
}

/* The length of the JSON escape at a backslash of a string marked
 * escaped: 2 for \" \\ \/ \b \f \n \r \t, 6 for \u and four
 * hexadecimal digits, or 0 for an invalid one (17.5.4, FOJS0007) */
static size_t
escapeLength(const xmlChar *s, size_t len, size_t pos) {
    size_t i;

    if (pos + 1 >= len)
        return(0);
    if (strchr("\"\\/bfnrt", s[pos + 1]) != NULL)
        return(2);
    if ((s[pos + 1] != 'u') || (len - pos < 6))
        return(0);
    for (i = 2; i < 6; i++) {
        if (!isHexDigit(s[pos + i]))
            return(0);
    }
    return(6);
}

static int
invalidEscape(xp3JsonWriter *w) {
    xp3FuncError(w->call, XP3_ERR_FOJS0007, "the input of fn:xml-to-json "
                 "has an invalid JSON escape in a string or key marked "
                 "escaped");
    return(-1);
}

/* The value of four hexadecimal digits */
static int
hexUnit(const xmlChar *s) {
    int value = 0;
    int i;

    for (i = 0; i < 4; i++) {
        int c = s[i];
        int digit = c - '0';

        if ((c >= 'a') && (c <= 'f'))
            digit = c - 'a' + 10;
        else if ((c >= 'A') && (c <= 'F'))
            digit = c - 'A' + 10;
        value = value * 16 + digit;
    }
    return(value);
}

/* The character of a valid escape of escapeLength(), and the length
 * of the escape, a surrogate pair of two \u escapes included */
static int
unescapeAt(const xmlChar *s, size_t len, size_t pos, size_t *used) {
    int unit;
    int low;

    *used = 2;
    switch (s[pos + 1]) {
        case 'b': return(0x08);
        case 'f': return(0x0C);
        case 'n': return(0x0A);
        case 'r': return(0x0D);
        case 't': return(0x09);
        case 'u': break;
        default: return(s[pos + 1]);
    }
    *used = 6;
    unit = hexUnit(s + pos + 2);
    if ((unit < 0xD800) || (unit > 0xDBFF))
        return(unit);
    /* escapeLength() checks the bounds, and is 6 only for \u */
    if ((escapeLength(s, len, pos + 6) != 6) || (s[pos + 6] != '\\'))
        return(unit);
    low = hexUnit(s + pos + 8);
    if ((low < 0xDC00) || (low > 0xDFFF))
        return(unit);
    *used = 12;
    return(0x10000 + ((unit - 0xD800) << 10) + (low - 0xDC00));
}

/*
 * The normalized key of a member of a map (17.5.4): the key, with its
 * escapes expanded if it is marked escaped-key. An unpaired surrogate
 * becomes the three bytes UTF-8 would give it, which no XML text
 * holds. Returns 0, or -1 after recording FOJS0007 or NO_MEMORY.
 */
static int
normalizeKey(xp3JsonWriter *w, xmlChar *key, size_t len, int escaped,
             xp3JsonKey *result) {
    size_t pos = 0;
    size_t out = 0;

    result->str = key;
    result->len = len;
    if (!escaped)
        return(0);
    /* Expanding never makes a key longer, so it is done in place */
    while (pos < len) {
        size_t used;
        int c;

        if (key[pos] != '\\') {
            key[out++] = key[pos++];
            continue;
        }
        if (escapeLength(key, len, pos) == 0)
            return(invalidEscape(w));
        c = unescapeAt(key, len, pos, &used);
        pos += used;
        out += (size_t) xp3EncodeChar(c, key + out);
    }
    result->len = out;
    return(0);
}

static int
compareKeys(const void *first, const void *second) {
    const xp3JsonKey *a = first;
    const xp3JsonKey *b = second;
    size_t len = (a->len < b->len) ? a->len : b->len;
    int ret = memcmp(a->str, b->str, len);

    if (ret != 0)
        return(ret);
    if (a->len != b->len)
        return((a->len < b->len) ? -1 : 1);
    return(0);
}

static void
freeKeys(xp3JsonKey *keys, size_t count) {
    size_t i;

    for (i = 0; i < count; i++)
        xmlFree(keys[i].str);
    xmlFree(keys);
}

/*
 * Check that no two members of a map element have the same normalized
 * key (17.5.4, FOJS0006), when the map is opened: the keys are sorted
 * and neighbours compared. Members without a key are left to
 * checkAttributes(). Returns 0, or -1 after recording an error.
 */
static int
checkKeys(xp3JsonWriter *w, xmlNodePtr map) {
    xp3JsonKey *keys = NULL;
    size_t count = 0;
    size_t cap = 0;
    xmlNodePtr child = NULL;
    size_t i;
    int ret = -1;

    while ((child = xp3AxisNext(XP3_AXIS_CHILD, map, child)) != NULL) {
        xmlNodePtr attr;
        xmlChar *key;
        size_t len;
        int escaped;

        if (xp3NodeGetKind(child) != XP3_NODE_ELEMENT)
            continue;
        attr = findAttribute(child, "key");
        if (attr == NULL)
            continue;
        if (booleanAttribute(w, child, "escaped-key", &escaped) < 0)
            goto done;
        if (count == cap) {
            size_t newCap = (cap > 0) ? cap * 2 : 8;
            xp3JsonKey *grown = NULL;

            if (newCap <= SIZE_MAX / sizeof(*keys))
                grown = xmlRealloc(keys, newCap * sizeof(*keys));
            if (grown == NULL) {
                xp3FuncError(w->call, XP3_ERR_NO_MEMORY, NULL);
                goto done;
            }
            keys = grown;
            cap = newCap;
        }
        key = nodeString(w, attr, &len);
        if (key == NULL)
            goto done;
        keys[count].str = key;
        count++;
        if (normalizeKey(w, key, len, escaped, &keys[count - 1]) < 0)
            goto done;
    }
    if (count > 1)
        qsort(keys, count, sizeof(*keys), compareKeys);
    for (i = 1; i < count; i++) {
        if (compareKeys(&keys[i - 1], &keys[i]) == 0) {
            invalidInput(w, "two members of a map with the same key");
            goto done;
        }
    }
    ret = 0;

done:
    freeKeys(keys, count);
    return(ret);
}

/*
 * Writing
 */

/*
 * The escape of a character in a string (17.5.4): the two-character
 * forms of JSON, \/ only in a string marked escaped (D101), and
 * otherwise \u with four upper-case hexadecimal digits for U+0001 to
 * U+001F and U+007F to U+009F. Returns NULL for a character that is
 * written as it is. out has room for 7 bytes.
 */
static const char *
escapeFor(int c, int escaped, char *out) {
    switch (c) {
        case '"': return("\\\"");
        case '\\': return("\\\\");
        case 0x08: return("\\b");
        case 0x0C: return("\\f");
        case 0x0A: return("\\n");
        case 0x0D: return("\\r");
        case 0x09: return("\\t");
        case '/':
            if (escaped)
                return("\\/");
            return(NULL);
        default:
            break;
    }
    if ((c < 0x20) || ((c >= 0x7F) && (c <= 0x9F))) {
        snprintf(out, 7, "\\u%04X", (unsigned int) c);
        return(out);
    }
    return(NULL);
}

/*
 * Write a string or key in quotes, escaped as 17.5.4 says. In one
 * marked escaped, a valid JSON escape is copied as it is and an
 * invalid one is FOJS0007. Bytes that are not UTF-8 are copied as
 * they are. Returns 0, or -1 after recording an error.
 */
static int
writeString(xp3JsonWriter *w, const xmlChar *s, size_t len, int escaped) {
    size_t start = 0;
    size_t pos = 0;

    if (put(w, "\"") < 0)
        return(-1);
    while (pos < len) {
        char buf[7];
        const char *escape;
        int bytes = 1;
        int c = s[pos];

        if (escaped && (c == '\\')) {
            size_t used = escapeLength(s, len, pos);

            if (used == 0)
                return(invalidEscape(w));
            pos += used;
            continue;
        }
        if (c >= 0x80) {
            size_t left = len - pos;

            bytes = (left > 4) ? 4 : (int) left;
            c = xp3GetUTF8Char(s + pos, &bytes);
            if (c < 0)
                bytes = 1;
        }
        escape = escapeFor(c, escaped, buf);
        if (escape == NULL) {
            pos += (size_t) bytes;
            continue;
        }
        if (xp3StrBufAppend(w->call, &w->out, s + start, pos - start) < 0)
            return(-1);
        if (put(w, escape) < 0)
            return(-1);
        pos += (size_t) bytes;
        start = pos;
    }
    if (xp3StrBufAppend(w->call, &w->out, s + start, pos - start) < 0)
        return(-1);
    return(put(w, "\""));
}

/* Write the key of a member of a map and what follows it. Returns 0
 * or -1. */
static int
writeKey(xp3JsonWriter *w, xmlNodePtr element) {
    xmlChar *key;
    size_t len;
    int escaped;
    int ret;

    if (booleanAttribute(w, element, "escaped-key", &escaped) < 0)
        return(-1);
    key = nodeString(w, findAttribute(element, "key"), &len);
    if (key == NULL)
        return(-1);
    ret = writeString(w, key, len, escaped);
    xmlFree(key);
    if (ret < 0)
        return(-1);
    if (w->indent)
        return(put(w, " : "));
    return(put(w, ":"));
}

/*
 * The content of a string, number or boolean element, whose children
 * may only be text, comments and processing instructions: its string
 * value. Returns it, to free, or NULL after recording an error.
 */
static xmlChar *
simpleContent(xp3JsonWriter *w, xmlNodePtr element, size_t *len) {
    xmlNodePtr child = NULL;

    while ((child = xp3AxisNext(XP3_AXIS_CHILD, element, child)) != NULL) {
        if (xp3NodeGetKind(child) == XP3_NODE_ELEMENT) {
            invalidInput(w, "an element in a string, number or boolean");
            return(NULL);
        }
    }
    return(nodeString(w, element, len));
}

/* Write a number as xs:string(xs:double(fn:string($E))) (17.5.4):
 * a value that doesn't cast, or casts to INF or NaN, is invalid.
 * Returns 0 or -1. */
static int
writeNumber(xp3JsonWriter *w, const xmlChar *text, size_t len) {
    xp3Atomic *str = xp3AtomicNewString(XP3_TYPE_UNTYPED_ATOMIC, text, len);
    xp3Atomic *number = NULL;
    xmlChar *canonical;
    xp3ErrCode err;
    int ret;

    if (str == NULL) {
        xp3FuncError(w->call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    err = xp3CastAtomic(str, XP3_TYPE_DOUBLE, &number);
    xp3AtomicUnref(str);
    if (err == XP3_ERR_NO_MEMORY) {
        xp3FuncError(w->call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    if (err != XP3_ERR_OK)
        return(invalidInput(w, "a number that is not an xs:double"));
    if (isnan(number->u.d) || isinf(number->u.d)) {
        xp3AtomicUnref(number);
        return(invalidInput(w, "a number that is INF or NaN"));
    }
    canonical = xp3AtomicToString(number);
    xp3AtomicUnref(number);
    if (canonical == NULL) {
        xp3FuncError(w->call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    ret = put(w, (const char *) canonical);
    xmlFree(canonical);
    return(ret);
}

/* Write a string, number or boolean element. Returns 0 or -1. */
static int
writeScalar(xp3JsonWriter *w, xmlNodePtr element, xp3JsonElement kind) {
    xmlChar *text;
    size_t len;
    int escaped = 0;
    int value;
    int ret = -1;

    text = simpleContent(w, element, &len);
    if (text == NULL)
        return(-1);
    if (kind == XP3_JSON_STRING) {
        if (booleanAttribute(w, element, "escaped", &escaped) == 0)
            ret = writeString(w, text, len, escaped);
    } else if (kind == XP3_JSON_NUMBER) {
        ret = writeNumber(w, text, len);
    } else {
        value = parseBoolean(text);
        if (value < 0)
            invalidInput(w, "a boolean that is not an xs:boolean");
        else if (value)
            ret = put(w, "true");
        else
            ret = put(w, "false");
    }
    xmlFree(text);
    return(ret);
}

/* Write a null element, which must be empty but for comments and
 * processing instructions (schema C.2). Returns 0 or -1. */
static int
writeNull(xp3JsonWriter *w, xmlNodePtr element) {
    xmlNodePtr child = NULL;

    while ((child = xp3AxisNext(XP3_AXIS_CHILD, element, child)) != NULL) {
        xp3NodeKind kind = xp3NodeGetKind(child);

        if ((kind == XP3_NODE_ELEMENT) || (kind == XP3_NODE_TEXT))
            return(invalidInput(w, "content in a null element"));
    }
    return(put(w, "null"));
}

/*
 * Open a map or array element: a frame, a level of the evaluation's
 * depth, and its opening brace or bracket, on a new line with indent
 * (D100). A map's keys are checked first. Returns 0, or -1 after
 * recording an error.
 */
static int
openContainer(xp3JsonWriter *w, xmlNodePtr element, int isMap) {
    xp3JsonOutFrame *frame;
    const char *open = "[";

    if (isMap) {
        open = "{";
        if (checkKeys(w, element) < 0)
            return(-1);
    }
    if (xp3FuncEnter(w->call) < 0)
        return(-1);
    if (w->depth == w->cap) {
        size_t cap = (w->cap > 0) ? w->cap * 2 : 16;
        xp3JsonOutFrame *frames = NULL;

        if (cap <= SIZE_MAX / sizeof(*frames))
            frames = xmlRealloc(w->frames, cap * sizeof(*frames));
        if (frames == NULL) {
            xp3FuncLeave(w->call);
            xp3FuncError(w->call, XP3_ERR_NO_MEMORY, NULL);
            return(-1);
        }
        w->frames = frames;
        w->cap = cap;
    }
    frame = &w->frames[w->depth];
    w->depth++;
    frame->element = element;
    frame->child = NULL;
    frame->isMap = isMap;
    frame->members = 0;
    if (putNewline(w, w->depth) < 0)
        return(-1);
    if (put(w, open) < 0)
        return(-1);
    return(putSpace(w));
}

/* Close the innermost map or array. Returns 0 or -1. */
static int
closeContainer(xp3JsonWriter *w) {
    const char *close = "]";

    w->depth--;
    xp3FuncLeave(w->call);
    if (w->frames[w->depth].isMap)
        close = "}";
    if (putSpace(w) < 0)
        return(-1);
    return(put(w, close));
}

/*
 * Write an element, with its key in a map: a scalar completely, a map
 * or array by opening it. Each costs a step. Returns 0, or -1 after
 * recording an error.
 */
static int
writeElement(xp3JsonWriter *w, xmlNodePtr element, xp3JsonPlace place) {
    int kind = elementKind(w, element);

    if (kind < 0)
        return(-1);
    if (xp3FuncSteps(w->call, 1) < 0)
        return(-1);
    if (checkAttributes(w, element, (xp3JsonElement) kind, place) < 0)
        return(-1);
    if ((place == XP3_JSON_IN_MAP) && (writeKey(w, element) < 0))
        return(-1);
    switch (kind) {
        case XP3_JSON_MAP:
            return(openContainer(w, element, 1));
        case XP3_JSON_ARRAY:
            return(openContainer(w, element, 0));
        case XP3_JSON_NULL:
            return(writeNull(w, element));
        default:
            break;
    }
    return(writeScalar(w, element, (xp3JsonElement) kind));
}

/*
 * The next member of the innermost map or array: its next element
 * child. Comments, processing instructions and whitespace text are
 * skipped (17.5.4), and other text is invalid. Returns 1 with the
 * member in *member, 0 after the last, or -1 after recording an error.
 */
static int
nextMember(xp3JsonWriter *w, xmlNodePtr *member) {
    xp3JsonOutFrame *frame = &w->frames[w->depth - 1];

    for (;;) {
        xmlNodePtr child = xp3AxisNext(XP3_AXIS_CHILD, frame->element,
                                       frame->child);
        xmlChar *text;
        size_t i;
        size_t len;

        if (child == NULL)
            return(0);
        frame->child = child;
        if (xp3NodeGetKind(child) == XP3_NODE_ELEMENT) {
            *member = child;
            return(1);
        }
        if (xp3NodeGetKind(child) != XP3_NODE_TEXT)
            continue;
        text = nodeString(w, child, &len);
        if (text == NULL)
            return(-1);
        for (i = 0; (i < len) && isXmlSpace(text[i]); i++)
            ;
        xmlFree(text);
        if (i < len)
            return(invalidInput(w, "text in a map or array"));
    }
}

/* Write the members of the open maps and arrays until all are closed,
 * depth first. Returns 0, or -1 after recording an error. */
static int
writeMembers(xp3JsonWriter *w) {
    while (w->depth > 0) {
        xp3JsonOutFrame *frame = &w->frames[w->depth - 1];
        xp3JsonPlace place = XP3_JSON_IN_ARRAY;
        xmlNodePtr member;
        int ret;

        if (frame->isMap)
            place = XP3_JSON_IN_MAP;
        ret = nextMember(w, &member);
        if (ret < 0)
            return(-1);
        if (ret == 0) {
            if (closeContainer(w) < 0)
                return(-1);
            continue;
        }
        if (frame->members > 0) {
            if (put(w, ",") < 0)
                return(-1);
            if (putNewline(w, w->depth + 1) < 0)
                return(-1);
        }
        frame->members++;
        /* Opening a member moves the frames */
        if (writeElement(w, member, place) < 0)
            return(-1);
    }
    return(0);
}

/*
 * The element a node of the input stands for (17.5.4): an element
 * itself, or the only element child of a document node that has no
 * text children. Returns it, or NULL after recording FOJS0006.
 */
static xmlNodePtr
inputElement(xp3JsonWriter *w, xmlNodePtr node) {
    xmlNodePtr child = NULL;
    xmlNodePtr element = NULL;
    xp3NodeKind kind = xp3NodeGetKind(node);

    if (kind == XP3_NODE_ELEMENT)
        return(node);
    if (kind != XP3_NODE_DOCUMENT) {
        invalidInput(w, "a node other than a document or element");
        return(NULL);
    }
    while ((child = xp3AxisNext(XP3_AXIS_CHILD, node, child)) != NULL) {
        kind = xp3NodeGetKind(child);
        if ((kind == XP3_NODE_TEXT) ||
            ((kind == XP3_NODE_ELEMENT) && (element != NULL))) {
            invalidInput(w, "a document node with text or more than one "
                         "element");
            return(NULL);
        }
        if (kind == XP3_NODE_ELEMENT)
            element = child;
    }
    if (element == NULL)
        invalidInput(w, "a document node without an element");
    return(element);
}

/**
 * fn:xml-to-json#1 and #2 (F&O 3.1, 17.5.4): the JSON text of a node
 * in the XML representation of JSON (17.4.2): an element valid against
 * the schema of C.2 once attributes in other namespaces than fn are
 * stripped, or a document node whose only child is one, with comments
 * and processing instructions around it. Members of a map whose keys
 * are the same once expanded are invalid. A number is written as
 * xs:double makes it, a boolean as true or false, and strings and keys
 * escaped as 17.5.4 says, with / escaped only in content marked
 * escaped (D101). With the option indent true, the text is laid out as
 * Saxon lays it out (D100). The input is walked depth first with a
 * stack of its own, a level of the evaluation's depth per map or array
 * and a step per element. The empty sequence gives the empty
 * sequence, before the options are read. Errors: XPTY0004 and
 * FORG0001 for an indent option that doesn't convert, FOJS0006 for
 * input that is not the XML representation of JSON, and FOJS0007 for
 * an invalid escape in a string or key marked escaped.
 *
 * @param call   the call
 * @param args   the node, node()?, and the options, map(*)
 * @param count  1 or 2
 * @returns the xs:string, or NULL on error
 */
xp3Value *
xp3FnXmlToJson(xp3FuncCall *call, xp3Value **args, int count) {
    xp3JsonWriter w;
    xmlNodePtr element;
    xp3Item item;

    if (xp3ValueCount(args[0]) == 0)
        return(xp3ValueEmpty());
    memset(&w, 0, sizeof(w));
    w.call = call;
    xp3StrBufInit(&w.out, "fn:xml-to-json");
    if ((count > 1) &&
        (booleanOption(call, args[1]->u.single.u.map, "indent",
                       "fn:xml-to-json", &w.indent) < 0))
        return(NULL);
    if (xp3ValueItemAt(args[0], 0, &item) <= 0) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(NULL);
    }
    /* The argument keeps the node's tree */
    xp3ItemUnref(item);
    element = inputElement(&w, item.u.node);
    if (element == NULL)
        return(NULL);
    if ((writeElement(&w, element, XP3_JSON_IN_TOP) < 0) ||
        (writeMembers(&w) < 0))
        goto error;
    xmlFree(w.frames);
    return(xp3StrBufFinish(call, &w.out));

error:
    while (w.depth > 0) {
        w.depth--;
        xp3FuncLeave(call);
    }
    xmlFree(w.frames);
    xmlFree(w.out.data);
    return(NULL);
}
