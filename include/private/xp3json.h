/**
 * @file
 *
 * @brief The JSON parser (internal)
 *
 * @copyright Copyright (C) 2026 Antonio Nešić (nesic.antonio@gmail.com).
 * See COPYING for the status of this software.
 *
 * @author Antonio Nešić (nesic.antonio@gmail.com)
 */

#ifndef XP3_XP3JSON_H
#define XP3_XP3JSON_H

#include <stddef.h>

#include <libxml/tree.h>
#include <libxml/xmlstring.h>

#include "private/xp3func.h"
#include "private/xp3value.h"

/*
 * Parsing a JSON text (RFC 7159) into the maps, arrays and atomic
 * values of fn:parse-json and fn:json-doc (F&O 3.1, 17.5.1 and
 * 17.5.2), or into the XML of fn:json-to-xml (17.5.3), in xp3json.c.
 * The caller reads the options from the options map and checks them
 * (xp3fnjson.c); the parser takes them as they are.
 */

/* What an object does with a key it has already (F&O 3.1, 17.5.1 and
 * 17.5.3, the duplicates option) */
typedef enum {
    XP3_JSON_USE_FIRST = 0,     /* keep the first entry */
    XP3_JSON_USE_LAST,          /* keep the last entry: parse-json */
    XP3_JSON_REJECT,            /* raise FOJS0003 */
    XP3_JSON_RETAIN             /* keep every entry: json-to-xml */
} xp3JsonDuplicates;

/* The options of a parse, converted and checked */
typedef struct {
    int liberal;                /* accept the deviations of D95 */
    int escape;                 /* keep special characters escaped */
    xp3JsonDuplicates duplicates;
    xp3FuncItem *fallback;      /* of arity 1, borrowed, or NULL; never
                                 * with escape */
    int rawNonXml;              /* fn:json-doc: a raw character XML
                                 * doesn't allow is read as its \uXXXX
                                 * escape (F&O 3.1, 17.5.2) */
} xp3JsonOptions;

xp3Value *
xp3JsonParse(xp3FuncCall *call, const xmlChar *text, size_t len,
             const xp3JsonOptions *options, const char *name);

int
xp3JsonParseXml(xp3FuncCall *call, const xmlChar *text, size_t len,
                const xp3JsonOptions *options, xmlDocPtr doc);

#endif /* XP3_XP3JSON_H */
