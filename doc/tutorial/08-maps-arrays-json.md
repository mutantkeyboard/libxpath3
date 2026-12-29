# 8. Maps, arrays and JSON

XPath 3.1 reads JSON as maps and arrays, queries them with the lookup operator, and passes functions around like any other value. This page reads the orders of a small shop from a JSON file with a duplicated key, a `null`, numbers that don't survive the trip and names in four scripts, queries them, and reads the results back in C.

You will learn:

- how to let `json-doc()` read files, and only the ones you choose
- how `?`, `?*` and dynamic calls find values in maps and arrays
- what becomes of `null`, of duplicate keys and of numbers on the way from JSON
- how to compute with function items: inline functions, `array:filter`, `sort`, partial application, `fold-left`
- which options `parse-json()` takes, and what it does with characters XML doesn't allow
- how to read a map and an array in C

The full program is [`examples/08-maps-arrays-json.c`](../../examples/08-maps-arrays-json.c), its documents [`examples/data/orders.json`](../../examples/data/orders.json) and [`examples/data/labels-utf16.json`](../../examples/data/labels-utf16.json), and its output [`examples/expected/08-maps-arrays-json.txt`](../../examples/expected/08-maps-arrays-json.txt).

## The data

```json
{
  "shop": "Café Bücher",
  "currency": "EUR",
  "tracking": 12345678901234567891,
  "orders": [
    {
      "id": "1001",
      "customer": "Zoë",
      "paid": true,
      "items": [
        { "sku": "A1", "qty": 2, "price": 12.50 },
        { "sku": "B7", "qty": 1, "price": 0.1 }
      ]
    },
    {
      "id": "1002",
      "customer": "Ελένη",
      "paid": false,
      "note": null,
      "items": []
    },
    {
      "id": "1003",
      "customer": "Ana",
      "paid": true,
      "paid": false,
      "items": [
        { "sku": "A1", "qty": 1, "price": 12.5 },
        { "sku": "C3", "qty": 3, "price": 0.2 },
        { "sku": "\ud83d\udcd6", "qty": 1, "price": 7 }
      ]
    }
  ]
}
```

The tracking number has 20 digits, the second order has no items and a `null` note, the third says `paid` twice, and its last item's code is a book emoji written as a pair of escaped surrogates. `labels-utf16.json` holds a label for each code, in UTF-16 with a byte order mark.

## Serving text resources

libxpath3 reads no file of its own. `json-doc()` gets its text from a text resolver that the application installs on the dynamic context: a function that gets an absolute URI and returns the bytes of the resource, or -1 to refuse. It works like the document resolver of [tutorial 7](07-untrusted-expressions.md), with the same rule: the URIs are names the program chooses, and only a plain file name under its own prefix is served.

```c
/* The URI the files of the data directory are served under */
#define SHOP_URI "http://example.com/shop/"
```

```c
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
```

`plainFileName()` is the check of tutorial 7: letters, digits, `-`, `_` and `.`, not starting with a dot. The buffer must come from `xmlMalloc()`, because the library takes it over and frees it with `xmlFree()`. The resolver returns bytes, not text: the library decodes them itself, so the resolver doesn't need to know the encoding. The static base URI makes `json-doc('orders.json')` ask for `http://example.com/shop/orders.json`:

```c
    /* Relative URIs in json-doc() are resolved against this */
    if ((sctx == NULL) || (dctx == NULL) ||
        (xp3SetBaseURI(sctx, BAD_CAST SHOP_URI) < 0)) {
        failures++;
        goto done;
    }
    xp3SetTextResolver(dctx, readTextFromDataDirectory, &files);
```

The text resolver is separate from the document resolver: F&O 3.1 keeps the text resources of the dynamic context apart from its documents ([14.6.5](https://www.w3.org/TR/2017/REC-xpath-functions-31-20170321/#func-unparsed-text), Notes), and a program may serve one kind and not the other.

## Lookups

```c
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
```

```text
Lookups:
json-doc('orders.json')?shop -> xs:string "Café Bücher"
json-doc('orders.json')?orders?*?customer -> xs:string "Zoë", xs:string "Ελένη", xs:string "Ana"
json-doc('orders.json')?orders?3?items?*?sku -> xs:string "A1", xs:string "C3", xs:string "📖"
json-doc('orders.json')?orders?*[?paid]?id -> xs:string "1001", xs:string "1003"
json-doc('orders.json')?orders(1)('customer') -> xs:string "Zoë"
json-doc('orders.json')?orders?1?gift -> ()
json-doc('orders.json')?orders?4 -> ERROR FOAY0001
```

**Why:**

- A JSON object becomes a map with `xs:string` keys, and a JSON array an array ([F&O 3.1, 17.5.1](https://www.w3.org/TR/2017/REC-xpath-functions-31-20170321/#func-parse-json)). `?shop` looks up a key, `?3` a position counted from 1, and `?*` takes every value of a map or every member of an array, in order for an array ([XPath 3.1, 3.11.3.2](https://www.w3.org/TR/2017/REC-xpath-31-20170321/#id-postfix-lookup)). A lookup applies to each item on its left, so `?orders?*?customer` gives the customer of every order in one sequence.
- The two escaped surrogates of the third item are one character, U+1F4D6, and print as one.
- Inside the predicate, `?paid` is the unary lookup, which applies to the context item ([XPath 3.1, 3.11.3.1](https://www.w3.org/TR/2017/REC-xpath-31-20170321/#id-unary-lookup)): the orders whose `paid` is true. The third order's `paid` is the first of its two, as the next section explains.
- A map is a function of its keys and an array a function of its positions, so `?orders(1)('customer')` is two dynamic function calls ([XPath 3.1, 3.2.2](https://www.w3.org/TR/2017/REC-xpath-31-20170321/#id-dynamic-function-invocation)) and means the same as `?orders?1?customer`.
- A key that isn't in the map gives the empty sequence, but a position that isn't in the array is an error, `FOAY0001`, as `array:get` raises it ([F&O 3.1, 17.3.2](https://www.w3.org/TR/2017/REC-xpath-functions-31-20170321/#func-array-get)). Check `array:size` first when a position may be missing.

## null and duplicate keys

```c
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
```

```text
null and duplicate keys:
json-doc('orders.json')?orders?2?note -> ()
json-doc('orders.json')?orders?2 ! (map:contains(., 'note'), map:contains(., 'gift')) -> xs:boolean true, xs:boolean false
json-doc('orders.json')?orders?3?paid -> xs:boolean true
json-doc('orders.json', map { 'duplicates': 'use-last' })?orders?3?paid -> xs:boolean false
json-doc('orders.json', map { 'duplicates': 'reject' }) -> ERROR FOJS0003
```

**Why:**

- `null` becomes the empty sequence (17.5.1), so `?note` gives `()` whether the note is `null` or missing. The map still has the entry, and `map:contains` ([F&O 3.1, 17.1.5](https://www.w3.org/TR/2017/REC-xpath-functions-31-20170321/#func-map-contains)) tells the two apart. In an array, `null` is a member that is the empty sequence, so `parse-json('["a", null]')` has two members while `?*` gives one item.
- RFC 7159, 4 only says that the names in an object "SHOULD be unique". The `duplicates` option of 17.5.1 decides: `use-first`, the default, keeps the first, `use-last` the last, and `reject` raises `FOJS0003`. Keys are compared after escapes are expanded, so `"paid"` and `"p\u0061id"` are the same key.

## Numbers

```c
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
```

```text
Numbers:
json-doc('orders.json')?orders?1?items?1?qty -> xs:double 2
json-doc('orders.json')?orders?3?items?2 ! (?qty * ?price) -> xs:double 0.6000000000000001
sum(json-doc('orders.json')?orders?*?items?* ! (?qty * ?price)) -> xs:double 45.2
format-number(sum(json-doc('orders.json')?orders?*?items?* ! (?qty * ?price)), '0.00') -> xs:string "45.20"
json-doc('orders.json')?tracking -> xs:double 1.2345678901234567E19
json-doc('orders.json')?orders?1?id + 1 -> ERROR XPTY0004
```

**Why:**

- Every JSON number becomes an `xs:double`, by the rules for casting a string to `xs:double` (17.5.1), so a quantity of 2 is the double 2, and prices are binary fractions, as in [tutorial 3](03-numbers.md). 0.2 has no exact binary value, so three times it is 0.6000000000000001; the sum of all items happens to round to 45.2. Format money with `format-number` for display, and don't compare computed doubles with `=`.
- A double has 15 to 17 significant digits, so the 20-digit tracking number loses its last digits on the way in: the closest double is 12345678901234567168, written in the shortest form that reads back as the same double, with an exponent because it is 10⁶ or more ([F&O 3.1, 19.1.1](https://www.w3.org/TR/2017/REC-xpath-functions-31-20170321/#casting-to-string)). The digits are gone before any query runs. Identifiers and other numbers whose digits matter belong in JSON strings; the expression can cast one with `xs:integer()` or `xs:decimal()` when it needs a number.
- The ids are strings, and a string is not cast for arithmetic as an untyped value would be, so `?id + 1` is `XPTY0004` ([XPath 3.1, 3.5](https://www.w3.org/TR/2017/REC-xpath-31-20170321/#id-arithmetic)). `xs:integer(?id) + 1` works.

## Function items

```c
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
```

```text
Function items:
let $total := function($o) { sum($o?items?* ! (?qty * ?price)) } return json-doc('orders.json')?orders?* ! $total(.) -> xs:double 25.1, xs:integer 0, xs:double 20.1
let $total := function($o) { sum($o?items?* ! (?qty * ?price), 0e0) } return json-doc('orders.json')?orders?* ! $total(.) -> xs:double 25.1, xs:double 0, xs:double 20.1
array:size(array:filter(json-doc('orders.json')?orders, function($o) { $o?paid })) -> xs:integer 2
sort(json-doc('orders.json')?orders?*, (), function($o) { -array:size($o?items) })?id -> xs:string "1003", xs:string "1001", xs:string "1002"
array:for-each(json-doc('orders.json')?orders, map:get(?, 'customer'))?* -> xs:string "Zoë", xs:string "Ελένη", xs:string "Ana"
let $qty := fold-left(json-doc('orders.json')?orders?*?items?*, map {}, function($m, $i) { map:put($m, $i?sku, sum(($m($i?sku), $i?qty))) }) return sort(map:keys($qty)) ! (. || '=' || $qty(.)) -> xs:string "A1=3", xs:string "B7=1", xs:string "C3=3", xs:string "📖=1"
```

**Why:**

- `function($o) { … }` is an inline function, a value like any other, bound to `$total` and called as `$total(.)`. The second order has no items, and the sum of an empty sequence is the `xs:integer` 0, because `sum($arg)` is `sum($arg, 0)` ([F&O 3.1, 14.4.5](https://www.w3.org/TR/2017/REC-xpath-functions-31-20170321/#func-sum)). So the totals are two doubles and an integer, which matters to a C program that reads them with one function. A second argument of `0e0` makes every total a double.
- `array:filter` keeps the members for which the function returns true ([F&O 3.1, 17.3.13](https://www.w3.org/TR/2017/REC-xpath-functions-31-20170321/#func-array-filter)). The function must return one `xs:boolean`: on a file where an order had no `paid`, `$o?paid` would be `()` and the call `XPTY0004`; `$o?paid = true()` is false for `()`.
- `sort` takes a key function as its third argument ([F&O 3.1, 16.2.6](https://www.w3.org/TR/2017/REC-xpath-functions-31-20170321/#func-sort)); the negated size puts the largest order first. The sort is stable, so orders of the same size would keep their order.
- `map:get(?, 'customer')` is a partial application ([XPath 3.1, 3.1.5](https://www.w3.org/TR/2017/REC-xpath-31-20170321/#id-function-calls)): the `?` leaves the first argument open, which makes a function of one argument that gets a map's customer. `array:for-each` calls it on every member ([F&O 3.1, 17.3.12](https://www.w3.org/TR/2017/REC-xpath-functions-31-20170321/#func-array-for-each)) and returns an array, which `?*` turns into a sequence.
- `fold-left` carries a value through a sequence ([F&O 3.1, 16.2.3](https://www.w3.org/TR/2017/REC-xpath-functions-31-20170321/#func-fold-left)), here a map from code to quantity, starting empty; `map:put` returns a new map each time, and `$m($i?sku)` is `()` for a code not seen yet, which `sum` skips. libxpath3 builds such a map in O(log n) per entry (`doc/DESIGN.md` 4.1). The order of `map:keys` is implementation-dependent ([F&O 3.1, 17.1.4](https://www.w3.org/TR/2017/REC-xpath-functions-31-20170321/#func-map-keys)), so the keys are sorted before they are printed.

## parse-json and its options

```c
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
```

```text
parse-json and its options:
parse-json('[1, 2,]') -> ERROR FOJS0001
parse-json('[1, 2,]', map { 'liberal': true() })?* -> xs:double 1, xs:double 2
parse-json('{"note": "tab\there"}')?note => string-length() -> xs:integer 8
parse-json('{"note": "tab\there"}', map { 'escape': true() })?note => string-length() -> xs:integer 9
parse-json('"\uFFFF"') => string-to-codepoints() -> xs:integer 65533
parse-json('"\uFFFF"', map { 'fallback': function($s) { '[' || $s || ']' } }) -> xs:string "[\uFFFF]"
parse-json('{"a": 1}', map { 'liberal': 'yes' }) -> ERROR XPTY0004
```

**Why:**

- `parse-json` parses a string; `json-doc` is `unparsed-text` followed by `parse-json` ([F&O 3.1, 17.5.2](https://www.w3.org/TR/2017/REC-xpath-functions-31-20170321/#func-json-doc)), so both take the same options.
- By default the text must be JSON as RFC 7159 defines it, and a comma before `]` is `FOJS0001`. With `liberal`, deviations are allowed in an implementation-defined way (17.5.1); libxpath3 accepts what Saxon-HE 12.5 accepts: a trailing comma, keys without quotes, numbers such as `+1`, `01` and `.5`, and a backslash before a character that starts no escape (`doc/DESIGN.md` 6.3). Comments and single quotes stay errors.
- In the C source `\\t` is a backslash and a `t`, so the JSON text holds the escape `\t`, and the string is `tab`, a tab and `here`: 8 characters. With `escape`, special characters stay escaped in the result, so the tab is the two characters `\t`, and the string has 9. The table of 17.5.1 gives `escape` the default true, but its own examples, the W3C test suite and Saxon use false, and the 4.0 draft of F&O says the 3.1 default "appears to have been an error"; libxpath3 uses false (`doc/DESIGN.md` 6.3).
- U+FFFF is not a character XML allows, so it can't be in an `xs:string`. Without options it becomes U+FFFD, 65533 (17.5.1). A `fallback` function gets the escape instead, as the six characters `\uFFFF`, and returns what goes in its place.
- Options are checked by the rules of [F&O 3.1, 1.5](https://www.w3.org/TR/2017/REC-xpath-functions-31-20170321/#options): `liberal` must be an `xs:boolean`, and the string `'yes'` is `XPTY0004`.

## Text resources

```c
static const Query resources[] = {
    { "json-doc('labels-utf16.json')?C3", NULL },
    { "json-doc('loans.xml')", "FOJS0001" },
    { "json-doc('../expected/08-maps-arrays-json.txt')", "FOUT1170" },
    { "json-doc('file:///etc/passwd')", "FOUT1170" },
    { "json-doc('orders.json#shop')", "FOUT1170" }
};
```

```c
    /* Three calls with one URI, one call of the resolver */
    files.calls = 0;
    failures += exRun(sctx, dctx, NULL,
                      "json-doc('orders.json')?shop, "
                      "json-doc('" SHOP_URI "orders.json')?currency, "
                      "count(json-doc('orders.json')?orders?*)", NULL);
    printf("calls of the resolver -> %d\n", files.calls);
```

```text
Text resources:
json-doc('labels-utf16.json')?C3 -> xs:string "Postkarte »Möwe«"
json-doc('loans.xml') -> ERROR FOJS0001
json-doc('../expected/08-maps-arrays-json.txt') -> ERROR FOUT1170
json-doc('file:///etc/passwd') -> ERROR FOUT1170
json-doc('orders.json#shop') -> ERROR FOUT1170
json-doc('orders.json')?shop, json-doc('http://example.com/shop/orders.json')?currency, count(json-doc('orders.json')?orders?*) -> xs:string "Café Bücher", xs:string "EUR", xs:integer 3
calls of the resolver -> 1
```

**Why:**

- `json-doc` must accept UTF-8, UTF-16 and UTF-32 and tell them apart by the first bytes of the resource (17.5.2). libxpath3 does that with the byte order mark, or without one by where the zero bytes of the first character fall, so the UTF-16 labels read like any other file. Bytes that don't decode are `FOUT1190`.
- `loans.xml`, the loans of tutorial 7, is served, since the resolver doesn't look at the contents, and decodes, but it isn't JSON: `FOJS0001`.
- The path through `..` and the `file:` URI are refused by the resolver, and a refusal is `FOUT1170`, the error for a resource that "cannot be used to retrieve the string representation of a resource" ([F&O 3.1, 14.6.5](https://www.w3.org/TR/2017/REC-xpath-functions-31-20170321/#func-unparsed-text)). A fragment identifier is `FOUT1170` too; the library raises it without asking the resolver.
- Within one evaluation the library asks the resolver once per absolute URI and keeps its answer, a refusal too, so `json-doc` gives the same text for the same URI, as the function's determinism requires. The relative and the absolute URI above are the same one after resolving. Every evaluation asks again. Each call of the resolver counts 1,000 steps against `xp3SetMaxSteps()`, and an evaluation may ask for at most 1,000 different URIs before it fails with `XPDY0130` (`doc/DESIGN.md` 7.3). The resolver may run in several threads at once, as the document resolver may.

## Reading maps and arrays in C

A result that is a map or an array is read with the functions of the C API, like any other item. A map's values are found by key, and the key is itself a sequence, here of one string:

```c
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
```

```c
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
```

An array is read by position, counted from 0 in C:

```c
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
```

```text
Reading maps and arrays in C:
total of Ελένη -> 0.00
total of Zoë -> 25.10
total of Ana -> 20.10
member 1 -> A1 x 1
member 2 -> C3 x 3
member 3 -> 📖 x 1
```

**Why:**

- `xp3SequenceMapKeys()`, `xp3SequenceMapGet()` and `xp3SequenceArrayMember()` return new sequences, which the caller frees; a value is a sequence because a map value or an array member may hold any number of items, `()` for a JSON `null`. The second argument of each is the position of the map or the array in the sequence it is read from.
- The keys come in libxpath3's own order, by a hash of each key, the same on every run but neither the order of the file nor an alphabetical one, and another processor has its own. Sort the keys when the order matters, in C or in the expression as above.
- The totals are doubles because of `0e0`. Without it, Ελένη's total would be the `xs:integer` 0; `xp3SequenceDouble()` reads that too, and `xp3SequenceAtomicType()` tells the two apart.
