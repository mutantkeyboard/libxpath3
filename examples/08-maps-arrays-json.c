/*
 * 08-maps-arrays-json.c: JSON as maps and arrays, queried with
 * lookups, the map and array functions and function items
 *
 * The program of doc/tutorial/08-maps-arrays-json.md. Run it with the
 * directory of the example documents:
 *
 *     08-maps-arrays-json examples/data
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <libxml/xmlmemory.h>
#include <libxml/xmlstring.h>
#include <libxpath3/xpath3.h>

#include "common.h"

/* The URI the files of the data directory are served under */
#define SHOP_URI "http://example.com/shop/"

/* The largest file the resolver reads */
#define MAX_TEXT_SIZE (1024 * 1024)

/* What the text resolver may read, and how often it was asked */
typedef struct {
    const char *dataDir;
    int calls;
} TextFiles;

/* A file name of letters, digits, '-', '_' and '.', not starting with
 * '.': no separator, no "..", nothing to decode */
static int
plainFileName(const char *name) {
    const char *cur;

    if ((name[0] == 0) || (name[0] == '.'))
        return(0);
    for (cur = name; *cur != 0; cur++) {
        if (!isalnum((unsigned char) *cur) && (strchr("-_.", *cur) == NULL))
            return(0);
    }
    return(1);
}

/*
 * The text resolver: SHOP_URI followed by a plain file name is that
 * file of the data directory, whose bytes go to the library in a
 * buffer from xmlMalloc(). Every other URI is refused with -1.
 */
static int
readTextFromDataDirectory(const xmlChar *uri, void *userData,
                          unsigned char **data, size_t *size) {
    TextFiles *files = userData;
    size_t prefixLength = strlen(SHOP_URI);
    const char *name;
    size_t pathSize;
    char *path;
    FILE *file;
    unsigned char *bytes;
    size_t length;

    files->calls++;
    if (strncmp((const char *) uri, SHOP_URI, prefixLength) != 0)
        return(-1);
    name = (const char *) uri + prefixLength;
    if (!plainFileName(name))
        return(-1);

    pathSize = strlen(files->dataDir) + 1 + strlen(name) + 1;
    path = malloc(pathSize);
    if (path == NULL)
        return(-1);
    snprintf(path, pathSize, "%s/%s", files->dataDir, name);
    file = fopen(path, "rb");
    free(path);
    if (file == NULL)
        return(-1);
    bytes = xmlMalloc(MAX_TEXT_SIZE);
    if (bytes == NULL) {
        fclose(file);
        return(-1);
    }
    length = fread(bytes, 1, MAX_TEXT_SIZE, file);
    fclose(file);
    if (length == MAX_TEXT_SIZE) {
        /* Too large for this program */
        xmlFree(bytes);
        return(-1);
    }
    *data = bytes;
    *size = length;
    return(0);
}

/* A query, and the error code it raises, or NULL if it succeeds */
typedef struct {
    const char *text;
    const char *expectedError;
} Query;

static const Query lookups[] = {
    { "json-doc('orders.json')?shop", NULL },
    { "json-doc('orders.json')?orders?*?customer", NULL },
    { "json-doc('orders.json')?orders?3?items?*?sku", NULL },
    { "json-doc('orders.json')?orders?*[?paid]?id", NULL },
    /* Maps and arrays are functions too */
    { "json-doc('orders.json')?orders(1)('customer')", NULL },
    /* A key that isn't there, and a position that isn't */
    { "json-doc('orders.json')?orders?1?gift", NULL },
    { "json-doc('orders.json')?orders?4", "FOAY0001" }
};

static const Query nulls[] = {
    { "json-doc('orders.json')?orders?2?note", NULL },
    { "json-doc('orders.json')?orders?2 ! "
      "(map:contains(., 'note'), map:contains(., 'gift'))", NULL },
    /* "paid" appears twice in the third order */
    { "json-doc('orders.json')?orders?3?paid", NULL },
    { "json-doc('orders.json', map { 'duplicates': 'use-last' })"
      "?orders?3?paid", NULL },
    { "json-doc('orders.json', map { 'duplicates': 'reject' })",
      "FOJS0003" }
};

static const Query numbers[] = {
    { "json-doc('orders.json')?orders?1?items?1?qty", NULL },
    { "json-doc('orders.json')?orders?3?items?2 ! (?qty * ?price)", NULL },
    { "sum(json-doc('orders.json')?orders?*?items?* ! (?qty * ?price))",
      NULL },
    { "format-number(sum(json-doc('orders.json')?orders?*?items?* ! "
      "(?qty * ?price)), '0.00')", NULL },
    { "json-doc('orders.json')?tracking", NULL },
    { "json-doc('orders.json')?orders?1?id + 1", "XPTY0004" }
};

static const Query functions[] = {
    { "let $total := function($o) { sum($o?items?* ! (?qty * ?price)) } "
      "return json-doc('orders.json')?orders?* ! $total(.)", NULL },
    { "let $total := function($o) "
      "{ sum($o?items?* ! (?qty * ?price), 0e0) } "
      "return json-doc('orders.json')?orders?* ! $total(.)", NULL },
    { "array:size(array:filter(json-doc('orders.json')?orders, "
      "function($o) { $o?paid }))", NULL },
    { "sort(json-doc('orders.json')?orders?*, (), "
      "function($o) { -array:size($o?items) })?id", NULL },
    { "array:for-each(json-doc('orders.json')?orders, "
      "map:get(?, 'customer'))?*", NULL },
    { "let $qty := fold-left(json-doc('orders.json')?orders?*?items?*, "
      "map {}, function($m, $i) "
      "{ map:put($m, $i?sku, sum(($m($i?sku), $i?qty))) }) "
      "return sort(map:keys($qty)) ! (. || '=' || $qty(.))", NULL }
};

static const Query strings[] = {
    { "parse-json('[1, 2,]')", "FOJS0001" },
    { "parse-json('[1, 2,]', map { 'liberal': true() })?*", NULL },
    { "parse-json('{\"note\": \"tab\\there\"}')?note => string-length()",
      NULL },
    { "parse-json('{\"note\": \"tab\\there\"}', map { 'escape': true() })"
      "?note => string-length()", NULL },
    { "parse-json('\"\\uFFFF\"') => string-to-codepoints()", NULL },
    { "parse-json('\"\\uFFFF\"', "
      "map { 'fallback': function($s) { '[' || $s || ']' } })", NULL },
    { "parse-json('{\"a\": 1}', map { 'liberal': 'yes' })", "XPTY0004" }
};

static const Query resources[] = {
    { "json-doc('labels-utf16.json')?C3", NULL },
    { "json-doc('loans.xml')", "FOJS0001" },
    { "json-doc('../expected/08-maps-arrays-json.txt')", "FOUT1170" },
    { "json-doc('file:///etc/passwd')", "FOUT1170" },
    { "json-doc('orders.json#shop')", "FOUT1170" }
};

/* Run a list of queries; returns the number that didn't behave */
static int
runQueries(const xp3StaticContext *sctx, xp3DynamicContext *dctx,
           const char *title, const Query *queries, size_t count) {
    size_t i;
    int failures = 0;

    printf("%s:\n", title);
    for (i = 0; i < count; i++)
        failures += exRun(sctx, dctx, NULL, queries[i].text,
                          queries[i].expectedError);
    return(failures);
}

/*
 * Evaluate a query that gives one map or array, or NULL after printing
 * why not.
 */
static xp3Sequence *
evaluateOne(const xp3StaticContext *sctx, xp3DynamicContext *dctx,
            const char *query) {
    xp3Error *error = NULL;
    xp3Expr *expr = xp3Compile(sctx, BAD_CAST query, &error);
    xp3Sequence *result = NULL;

    if (expr != NULL)
        result = xp3Evaluate(expr, dctx, &error);
    if (result == NULL) {
        exPrintError(error);
        printf("\n");
    }
    xp3ErrorFree(error);
    xp3FreeExpr(expr);
    return(result);
}

/* The value of an entry of a map whose keys are strings, or NULL */
static xp3Sequence *
mapValue(const xp3Sequence *map, const char *name) {
    const xmlChar *names[1];
    xp3Sequence *key;
    xp3Sequence *value;

    names[0] = BAD_CAST name;
    key = xp3NewStringSequence(names, 1);
    if (key == NULL)
        return(NULL);
    value = xp3SequenceMapGet(map, 0, key);
    xp3FreeSequence(key);
    return(value);
}

/*
 * A map built by XPath, read in C: the total of each customer, in the
 * order of the map's keys.
 */
static int
readTotals(const xp3StaticContext *sctx, xp3DynamicContext *dctx) {
    xp3Sequence *totals;
    xp3Sequence *keys;
    size_t i;
    int failures = 0;

    totals = evaluateOne(sctx, dctx,
                         "map:merge(json-doc('orders.json')?orders?* ! "
                         "map { ?customer: "
                         "sum(?items?* ! (?qty * ?price), 0e0) })");
    if (totals == NULL)
        return(1);
    keys = xp3SequenceMapKeys(totals, 0);
    if (keys == NULL) {
        xp3FreeSequence(totals);
        return(1);
    }
    for (i = 0; i < xp3SequenceLength(keys); i++) {
        xmlChar *name = xp3SequenceStringValue(keys, i);
        xp3Sequence *value = NULL;
        double total;

        if (name != NULL)
            value = mapValue(totals, (const char *) name);
        if ((value != NULL) && (xp3SequenceDouble(value, 0, &total) == 0)) {
            printf("total of ");
            exPrintText(name);
            printf(" -> %.2f\n", total);
        } else {
            failures++;
        }
        xp3FreeSequence(value);
        xmlFree(name);
    }
    xp3FreeSequence(keys);
    xp3FreeSequence(totals);
    return(failures);
}

/*
 * An array of maps from JSON, read in C member by member.
 */
static int
readItems(const xp3StaticContext *sctx, xp3DynamicContext *dctx) {
    xp3Sequence *items;
    size_t size;
    size_t i;
    int failures = 0;

    items = evaluateOne(sctx, dctx, "json-doc('orders.json')?orders?3?items");
    if (items == NULL)
        return(1);
    if (xp3SequenceArraySize(items, 0, &size) < 0) {
        xp3FreeSequence(items);
        return(1);
    }
    for (i = 0; i < size; i++) {
        xp3Sequence *item = xp3SequenceArrayMember(items, 0, i);
        xp3Sequence *sku = NULL;
        xp3Sequence *qty = NULL;
        xmlChar *skuText = NULL;
        double count;

        if (item != NULL) {
            sku = mapValue(item, "sku");
            qty = mapValue(item, "qty");
        }
        if (sku != NULL)
            skuText = xp3SequenceStringValue(sku, 0);
        if ((skuText != NULL) && (qty != NULL) &&
            (xp3SequenceDouble(qty, 0, &count) == 0)) {
            printf("member %lu -> ", (unsigned long) (i + 1));
            exPrintText(skuText);
            printf(" x %g\n", count);
        } else {
            failures++;
        }
        xmlFree(skuText);
        xp3FreeSequence(qty);
        xp3FreeSequence(sku);
        xp3FreeSequence(item);
    }
    xp3FreeSequence(items);
    return(failures);
}

int
main(int argc, char **argv) {
    xp3StaticContext *sctx = NULL;
    xp3DynamicContext *dctx = NULL;
    TextFiles files;
    int failures = 0;

    if (argc != 2) {
        fprintf(stderr, "usage: %s DATA-DIRECTORY\n", argv[0]);
        return(2);
    }

    files.dataDir = argv[1];
    files.calls = 0;
    sctx = xp3NewStaticContext();
    dctx = xp3NewDynamicContext();
    /* Relative URIs in json-doc() are resolved against this */
    if ((sctx == NULL) || (dctx == NULL) ||
        (xp3SetBaseURI(sctx, BAD_CAST SHOP_URI) < 0)) {
        failures++;
        goto done;
    }
    xp3SetTextResolver(dctx, readTextFromDataDirectory, &files);

    failures += runQueries(sctx, dctx, "Lookups", lookups,
                           sizeof(lookups) / sizeof(lookups[0]));
    failures += runQueries(sctx, dctx, "null and duplicate keys", nulls,
                           sizeof(nulls) / sizeof(nulls[0]));
    failures += runQueries(sctx, dctx, "Numbers", numbers,
                           sizeof(numbers) / sizeof(numbers[0]));
    failures += runQueries(sctx, dctx, "Function items", functions,
                           sizeof(functions) / sizeof(functions[0]));
    failures += runQueries(sctx, dctx, "parse-json and its options",
                           strings, sizeof(strings) / sizeof(strings[0]));
    failures += runQueries(sctx, dctx, "Text resources", resources,
                           sizeof(resources) / sizeof(resources[0]));

    /* Three calls with one URI, one call of the resolver */
    files.calls = 0;
    failures += exRun(sctx, dctx, NULL,
                      "json-doc('orders.json')?shop, "
                      "json-doc('" SHOP_URI "orders.json')?currency, "
                      "count(json-doc('orders.json')?orders?*)", NULL);
    printf("calls of the resolver -> %d\n", files.calls);

    printf("Reading maps and arrays in C:\n");
    failures += readTotals(sctx, dctx);
    failures += readItems(sctx, dctx);

done:
    xp3FreeDynamicContext(dctx);
    xp3FreeStaticContext(sctx);
    if (failures > 0)
        return(1);
    return(0);
}
