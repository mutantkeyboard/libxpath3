# libxpath3

[![pipeline](https://gitlab.gnome.org/mutantkeyboard/libxpath3/badges/main/pipeline.svg)](https://gitlab.gnome.org/mutantkeyboard/libxpath3/-/pipelines?ref=main)
[![coverage](https://gitlab.gnome.org/mutantkeyboard/libxpath3/badges/main/coverage.svg)](https://gitlab.gnome.org/mutantkeyboard/libxpath3/-/pipelines?ref=main)

libxpath3 is an XPath 3.1 engine in C for documents parsed with [libxml2](https://gitlab.gnome.org/GNOME/libxml2). It evaluates expressions directly on libxml2's tree, so existing libxml2 code can use it without converting documents.

> **Status: 0.x, and the API may still change before 1.0.** libxpath3 evaluates paths, operators and most of the XPath 2.0 function library: strings, regular expressions, sequences, numbers, nodes, dates, times and durations, the formatting functions of XPath 3.0, functions the application registers, and function items: inline functions, named function references, partial application, dynamic calls and the higher-order functions `for-each`, `filter`, the folds, `for-each-pair`, `sort` and `apply`, maps: constructors, lookups and the `map:` functions, arrays: constructors, lookups and the `array:` functions, JSON: `parse-json`, `json-doc`, `json-to-xml` and `xml-to-json`, the functions that build nodes, `analyze-string`, `parse-xml` and `parse-xml-fragment`, and the functions that read the environment: `unparsed-text` and its companions, the environment variables, `random-number-generator`, `collation-key` and `default-language`. Still to come, from XPath 3.0 and 3.1, is `serialize`. [Conformance](#conformance) has the details and the test results.

## Quick start

The library builds with Meson or with CMake. Both build the `xpath3` command-line tool and the tests with it. You need a C99 compiler and libxml2 2.9 or later; on macOS, use Homebrew's libxml2 as [macOS](#macos) shows.

```sh
meson setup build && meson compile -C build && meson test -C build
# or
cmake -S . -B build-cmake && cmake --build build-cmake && ctest --test-dir build-cmake
```

To get a feel for XPath 3.1 before writing any C, try expressions with the tool (after CMake it is `build-cmake/tools/xpath3`):

```sh
build/tools/xpath3 --types '1 div 3, xs:date("2026-12-10") + xs:dayTimeDuration("P30D")'   # xs:decimal 0.333333333333333333, xs:date 2027-01-09
build/tools/xpath3 --text '//book[count(author) > 1]/title' examples/data/library.xml   # Three Hands
```

[Command line](#command-line) has more on the tool, [Usage](#usage) shows the C API, and [Building the project](#building-the-project) has the details for each platform.

## Features and scope

- **XPath 3.1 on libxml2's tree**, using only libxml2's public API.
- **XPath 2.0 and 3.0 too.** XPath 3.1 is backwards compatible, so 2.0 and 3.0 expressions work with the same API. An option restricts the language to a specific version.
- **Exact arithmetic.** `xs:decimal` and `xs:integer` have arbitrary precision.
- **Dates, times and durations** as XML Schema 1.1 defines them: all nine date and time types and the three duration types, years from -2,147,483,647 to 2,147,483,647 with a year 0, and seconds to the nanosecond.
- **Extension functions in C**, registered with a signature as the specification writes them, such as `u:f($a as xs:string?) as xs:decimal`. Arguments and results are converted and checked like those of the built-in functions.
- **Safe for untrusted input.** Limits on recursion, operation count and sizes, and no file or network access: `doc()` reads only the documents that a resolver the application installs gives it.
- **Close to libxml2.** MIT licensed and following libxml2's conventions: its memory functions, error reporting, and Meson and CMake builds.

Not in scope:

- **libxml2's XPath 1.0 engine.** It stays as it is, and its behaviour does not change.
- **XSLT.** XSLT 2.0 and 3.0 are not planned. A processor could be built on this library later.
- **Schema-aware processing.** Only the built-in XML Schema types are supported.
- **XQuery and streaming.**

## Command line

The `xpath3` tool, installed with the library, evaluates one expression against XML files in the style of `xmllint --xpath`, and prints each item of the result on a line of its own: nodes as XML, atomic values as strings.

```sh
xpath3 '//title' books.xml
xpath3 'string-join(//title ! upper-case(.), ", ")' books.xml   # DUNE, EMMA
xpath3 -n a=http://www.w3.org/2005/Atom --var min=2 'count(//a:entry) >= $min' feed.xml   # true or false
xpath3 --types '1 div 3, 1e0 div 3, xs:date("2026-12-10") + xs:dayTimeDuration("P30D")'
```

The last one needs no file, and prints each value with its type:

```
xs:decimal 0.333333333333333333
xs:double 0.3333333333333333
xs:date 2027-01-09
```

The exit status is 0 if a result was not empty, 1 if every result was empty, and 2 on an error, which is reported with its code, such as `XPTY0004`, and with a caret under its place in the expression. `-f FILE` reads the expression from a file, `--text` prints string values only, `--allow-doc` lets `doc()` and `unparsed-text()` read local files, and `--allow-env` lets `environment-variable()` read the environment. The manual page, [`doc/xpath3.1`](doc/xpath3.1), has every option; `meson setup -Dtools=disabled` and CMake's `XP3_BUILD_TOOLS=OFF` leave the tool out. [Installing](#installing) shows how to make `xpath3` available from any shell on Linux, macOS and Windows.

### In scripts

Unprefixed names in an expression are in no namespace, so in a document with a default namespace, such as an Atom feed, `//title` matches nothing and the tool exits 1 without a message. Declare a prefix with `-n`, or give the namespace of unprefixed element names with `--default-namespace`:

```sh
xpath3 -n a=http://www.w3.org/2005/Atom '//a:title' feed.xml
xpath3 --default-namespace http://www.w3.org/2005/Atom '//title' feed.xml
```

Put the expression in single quotes, so that the shell leaves `$`, `*` and `[` alone, and write strings inside it in double quotes. A value that contains an apostrophe, or comes from a shell variable, is easier to pass with `--var`, as `xs:untypedAtomic`. A long expression can go in a file read with `-f`.

```sh
xpath3 --text '//book[contains(title, "Dune")]/author' books.xml
xpath3 --var t="Rock 'n' roll" --var who="$USER" '//song[title = $t][owner = $who]' songs.xml
```

A boolean result is a result even when it is false, so `count(//a:entry) >= $min` exits 0 either way. To exit 1 when a condition is false, filter it with `[.]`, which turns `false` into the empty sequence. A check in CI can then tell a finding from a failure of the check itself:

```sh
xpath3 -n a=http://www.w3.org/2005/Atom '(count(//a:entry) >= 2)[.]' feed.xml

xpath3 -n a=http://www.w3.org/2005/Atom '//a:entry[not(a:updated)]' feed.xml
case $? in
  0) echo "entries without <updated>"; exit 1 ;;
  1) echo "ok" ;;
  *) echo "xpath3 failed"; exit 2 ;;
esac
```

## Usage

Compile an expression once, then evaluate it on a document with a dynamic context. Link with `pkg-config --cflags --libs libxpath3`.

```c
#include <stdio.h>
#include <libxml/parser.h>
#include <libxpath3/xpath3.h>

int
main(void) {
    static const char xml[] = "<order><item qty='3' price='2.50'/>"
                              "<item qty='1' price='10'/></order>";
    xmlDocPtr doc = xmlReadMemory(xml, sizeof(xml) - 1, NULL, NULL, 0);
    xp3StaticContext *sctx = xp3NewStaticContext();
    xp3DynamicContext *dctx = xp3NewDynamicContext();
    const int64_t min = 2;
    xp3Sequence *minSeq = xp3NewIntegerSequence(&min, 1);
    xp3Error *error = NULL;
    xp3Expr *expr;
    xp3Sequence *result;
    size_t i;

    /* $min is declared for compiling and bound for evaluating */
    xp3DeclareVariable(sctx, NULL, BAD_CAST "min");
    expr = xp3Compile(sctx, BAD_CAST "for $i in /order/item[@qty >= $min] "
                                     "return $i/@qty * $i/@price", &error);
    if (expr == NULL) {
        fprintf(stderr, "%s: %s\n", xp3ErrorCode(error),
                xp3ErrorMessage(error));
        return(1);
    }

    xp3SetContextNode(dctx, (xmlNodePtr) doc);
    xp3BindVariable(dctx, NULL, BAD_CAST "min", minSeq);
    result = xp3Evaluate(expr, dctx, &error);
    for (i = 0; i < xp3SequenceLength(result); i++) {
        double total;

        if (xp3SequenceDouble(result, i, &total) == 0)
            printf("%s: %g\n",
                   xp3AtomicTypeName(xp3SequenceAtomicType(result, i)),
                   total);
    }

    xp3FreeSequence(result);
    xp3FreeSequence(minSeq);
    xp3FreeExpr(expr);
    xp3FreeDynamicContext(dctx);
    xp3FreeStaticContext(sctx);
    xmlFreeDoc(doc);
    return(0);
}
```

This prints `double: 7.5`: attributes are untyped, so the multiplication casts them to `xs:double`.

The dynamic context also gives the current date and time, which `current-dateTime()`, `current-date()` and `current-time()` return, and the implicit timezone, which `implicit-timezone()` returns and comparisons, subtraction and `adjust-*-to-timezone` with one argument use for dates and times without a timezone. By default, an evaluation that needs them reads the system clock once and takes the local offset at that moment; both then stay the same for the whole evaluation. An application can set either, for example to get the same results on every machine:

```c
xp3SetCurrentDateTime(dctx, BAD_CAST "2026-11-19T12:00:00+01:00");  /* NULL: the clock again */
xp3SetImplicitTimezone(dctx, 60);           /* minutes; XP3_TIMEZONE_LOCAL: the default again */
```

Without `xp3SetImplicitTimezone()`, the timezone of a current dateTime that was set is the implicit timezone. With both set, `current-dateTime()` gives the instant that was set in the implicit timezone, as F&O 3.1, 15.3 requires.

The static context can have a static base URI, which `static-base-uri()` returns and `resolve-uri()` with one argument and relative collation URIs resolve against. Expressions keep a copy, so the static context can be freed after compiling. The dynamic context can have a trace function, which `trace()` calls with its value and label; without one, `trace()` returns its value and the library prints nothing:

```c
xp3SetBaseURI(sctx, BAD_CAST "http://example.com/docs/");  /* absolute; NULL: none */
xp3SetTraceFunc(dctx, myTrace, myData);  /* void myTrace(const xp3Sequence *value, const xmlChar *label, void *data) */
```

The dynamic context can also have a document resolver, the only way `doc()` and `doc-available()` reach a document. It gets an absolute URI, which the library resolves against the static base URI first, and returns a parsed document or NULL. One evaluation asks it once per URI, so the same URI gives the same document, and the application owns the documents. Without a resolver, `doc()` raises `FODC0002`. [Tutorial 7](doc/tutorial/07-untrusted-expressions.md) has one that serves the files of one directory:

```c
xp3SetDocumentResolver(dctx, myResolver, myData);  /* xmlDocPtr myResolver(const xmlChar *uri, void *data); NULL: none */
```

`json-doc()` and `unparsed-text()` with its companions read text resources from a text resolver of their own, which gets an absolute URI in the same way and returns the bytes in a buffer from `xmlMalloc()`, which the library takes over and decodes. Without one, they raise `FOUT1170`, and `unparsed-text-available()` returns false. [Tutorial 8](doc/tutorial/08-maps-arrays-json.md) has one:

```c
xp3SetTextResolver(dctx, myTextResolver, myData);  /* int myTextResolver(const xmlChar *uri, void *data, unsigned char **bytes, size_t *size); 0 or -1; NULL: none */
```

`environment-variable()` and `available-environment-variables()` see the variables the application passes, as `NAME=VALUE` strings in UTF-8 in a NULL-terminated array, the format of `environ`. The library copies them, and each evaluation sees the list as it was when it started. Without a list there are none, so an expression reads nothing of the process environment unless the application allows it:

```c
static const char *const env[] = { "LANG=en_US.UTF-8", "STAGE=test", NULL };
xp3SetEnvironment(dctx, env);  /* or environ; NULL: none; -1 for a string that isn't UTF-8 */
```

`format-number()` with three arguments names a decimal format of the static context, which the application declares, as an XSLT processor does for `xsl:decimal-format`. Properties not listed keep their defaults, declaring a name again replaces it, NULL as the name declares the unnamed format of `format-number()` with two arguments, and expressions keep a copy of the formats they were compiled with:

```c
static const xp3DecimalFormatSetting european[] = {
    { XP3_DECIMAL_FORMAT_DECIMAL_SEPARATOR, BAD_CAST "," },
    { XP3_DECIMAL_FORMAT_GROUPING_SEPARATOR, BAD_CAST "." }
};
xp3DeclareDecimalFormat(sctx, NULL, BAD_CAST "european", european, 2);
/* format-number(1234.5, '#.##0,00', 'european') is "1.234,50" */
```

### Tutorials

[`doc/tutorial/`](doc/tutorial/README.md) has seven tutorials, from a first query to accepting expressions from users. Each walks through a complete program in `examples/`, run as a test on a document full of the input that real data contains: mixed content, namespaces bound twice, numbers in five notations, dates in every timezone.

## Conformance

Conformance is measured against the W3C [QT3 test suite](https://github.com/w3c/qt3tests), and the pass rate is published here with each release. Fuzzers with allocation-failure injection run in the same style as libxml2's.

Where the specifications leave a choice to the implementation, libxpath3 should behave like [Saxon](https://www.saxonica.com/), the de facto reference implementation that most existing stylesheets and Schematron rule sets are tested against. The same input then gives the same result in both. The first such choice is the precision of decimal division, which was measured with Saxon-HE 10.9 and 12.5; `doc/DESIGN.md` (section 4.3) has the rule and how to repeat the measurement. However, where the specifications are explicit, they win over Saxon.

The gate is compile-only mode: each expression is compiled with the namespaces and variables of its test environment. A test passes if it compiles when the expected result allows that, or fails with the expected error code. An expected static error (`XPST…`, `XQST…`) must be raised by compiling, unless the expression calls `fn:error`, which can raise any code when it runs. Tests that need features outside the scope above (schema awareness, the namespace axis, XQuery, XSLT) are not applicable. Against QT3 commit `201a6e4`:

| Spec | Passed | Failed | Not applicable |
|---|---|---|---|
| XPath 2.0 | 15,292 | 0 | 16,529 |
| XPath 3.0 | 19,372 | 1 (known) | 12,448 |
| XPath 3.1 | 21,999 | 1 (known) | 9,821 |

The known failure, `fn-serialize/serialize-xml-012`, uses the namespace axis without declaring that it needs it. Without the namespace axis, the specification requires the static error XPST0010, which libxpath3 raises; the test expects the error of serializing a namespace node instead. `qt3/known-failures-*.txt` lists it with that explanation.

The evaluator handles paths, predicates, `for`, `let`, `some`, `every`, `if`, the logical, comparison and arithmetic operators, ranges, `union`, `intersect`, `except`, `||`, the simple map `!`, arrows, `cast`, `castable`, `instance of` and `treat`, and function items: inline functions, named function references such as `upper-case#1`, partial application such as `substring(?, 2)`, and dynamic calls, maps: map constructors, the lookup operator `?` and maps called as functions, and arrays: square and curly array constructors, lookups and arrays called as functions. Function calls apply the function conversion rules, and a function item passed where a typed function test is expected is coerced to it. A function item in a result can be called from C with `xp3CallFunction()`, also after its expression is freed, and an extension function calls one it was given with `xp3FunctionCallItem()`, within the evaluation and its limits. A map in a result is read from C with `xp3SequenceMapSize()`, `xp3SequenceMapKeys()` and `xp3SequenceMapGet()`, and one built with `xp3NewMapSequence()` can be bound to a variable; an array is read with `xp3SequenceArraySize()` and `xp3SequenceArrayMember()` and built with `xp3NewArraySequence()`. Maps and arrays are function items, so `xp3CallFunction()` and `xp3FunctionCallItem()` call them too. These functions are implemented; any other raises `UNSUPPORTED` when called:

| Area | Functions |
|---|---|
| Booleans and sequences | `true`, `false`, `not`, `boolean`, `exists`, `empty`, `count`, `sum`, `avg`, `min`, `max`, `distinct-values`, `index-of`, `deep-equal`, `exactly-one`, `zero-or-one`, `one-or-more`, `position`, `last`, `head`, `tail`, `reverse`, `subsequence`, `remove`, `insert-before`, `unordered` |
| Accessors, errors and tracing | `string`, `data`, `number`, `nilled`, `error`, `trace` |
| Strings | `concat`, `string-join`, `string-length`, `substring`, `substring-before`, `substring-after`, `contains`, `starts-with`, `ends-with`, `normalize-space`, `normalize-unicode` (NFC, NFD, NFKC and NFKD), `upper-case`, `lower-case`, `translate`, `compare`, `codepoint-equal`, `codepoints-to-string`, `string-to-codepoints`, `contains-token`, `tokenize` with one argument, `default-collation`, `collation-key` (XPath 3.1) |
| Regular expressions | `matches`, `replace`, `tokenize` with a pattern, `analyze-string` (XPath 3.0 and later) |
| URIs | `resolve-uri`, `static-base-uri`, `encode-for-uri`, `iri-to-uri`, `escape-html-uri` |
| Documents | `doc`, `doc-available`; `collection` and `uri-collection` raise an error, as there are no collections; `parse-xml`, `parse-xml-fragment` (XPath 3.0 and later) |
| Nodes and namespaces | `name`, `local-name`, `namespace-uri`, `node-name`, `lang`, `root`, `path`, `has-children`, `innermost`, `outermost`, `base-uri`, `document-uri`, `generate-id`, `id`, `element-with-id`, `idref`, `in-scope-prefixes`, `namespace-uri-for-prefix` |
| QNames | `QName`, `resolve-QName`, `prefix-from-QName`, `local-name-from-QName`, `namespace-uri-from-QName`, and the cast and constructor `xs:QName('p:local')`, which resolve the prefix with the namespaces of the static context |
| Numbers | `abs`, `ceiling`, `floor`, `round`, `round-half-to-even`, and the `math:` functions `pi`, `exp`, `exp10`, `log`, `log10`, `pow`, `sqrt`, `sin`, `cos`, `tan`, `asin`, `acos`, `atan`, `atan2` |
| Durations | `years-from-duration`, `months-from-duration`, `days-from-duration`, `hours-from-duration`, `minutes-from-duration`, `seconds-from-duration` |
| Dates and times | `year-from-dateTime`, `month-from-dateTime`, `day-from-dateTime`, `hours-from-dateTime`, `minutes-from-dateTime`, `seconds-from-dateTime`, `timezone-from-dateTime`, `year-from-date`, `month-from-date`, `day-from-date`, `timezone-from-date`, `hours-from-time`, `minutes-from-time`, `seconds-from-time`, `timezone-from-time`, `dateTime`, `adjust-dateTime-to-timezone`, `adjust-date-to-timezone`, `adjust-time-to-timezone`, `parse-ietf-date`, `current-dateTime`, `current-date`, `current-time`, `implicit-timezone` |
| Functions | `function-lookup`, `function-name`, `function-arity`, `for-each`, `filter`, `fold-left`, `fold-right`, `for-each-pair` (XPath 3.0 and later), `sort`, `apply` (XPath 3.1) |
| Maps | `map:merge`, `map:size`, `map:keys`, `map:contains`, `map:get`, `map:find`, `map:put`, `map:entry`, `map:remove`, `map:for-each` (XPath 3.1) |
| Arrays | `array:size`, `array:get`, `array:put`, `array:append`, `array:subarray`, `array:remove`, `array:insert-before`, `array:head`, `array:tail`, `array:reverse`, `array:join`, `array:for-each`, `array:filter`, `array:fold-left`, `array:fold-right`, `array:for-each-pair`, `array:sort`, `array:flatten` (XPath 3.1) |
| JSON | `parse-json`, `json-doc`, `json-to-xml`, `xml-to-json` (XPath 3.1) |
| Text resources and the environment | `unparsed-text`, `unparsed-text-lines`, `unparsed-text-available`, `environment-variable`, `available-environment-variables` (XPath 3.0 and later), `random-number-generator`, `default-language` (XPath 3.1) |
| Formatting | `format-integer`, `format-number`, `format-date`, `format-time`, `format-dateTime` (XPath 3.0 and later) |

Where the specifications leave room, or where the behaviour is worth knowing before relying on it:

- **Collations.** The Unicode codepoint collation and the HTML ASCII case-insensitive collation are supported. UCA collation URIs fall back to the codepoint collation. A relative collation URI is resolved against the static base URI. `collation-key` gives the UTF-8 bytes of the string, with A to Z as a to z for the HTML ASCII collation, so keys compare as `compare` does (`doc/DESIGN.md` 5, 6.3).
- **Text resources.** `unparsed-text`, `unparsed-text-lines` and `unparsed-text-available` ask the text resolver of the dynamic context, once per URI and evaluation for them and `json-doc` together. Without an encoding argument, a byte order mark or the first bytes choose UTF-8, UTF-16 or UTF-32, and UTF-8 is the default; with one, it wins over a byte order mark. The encodings are UTF-8, UTF-16 and UTF-32 with their byte orders, ISO-8859-1 and US-ASCII, decoded by the library on every platform; any other name raises `FOUT1190`. Bytes that don't decode raise `FOUT1190`, with or without an encoding argument, and so do characters XML doesn't allow (`doc/DESIGN.md` 6.3).
- **The environment.** `environment-variable` and `available-environment-variables` see only the variables the application passes with `xp3SetEnvironment()`, none by default. `default-language` is `en`, the only language of the formatting functions. `random-number-generator` is SplitMix64, so a seed gives the same numbers in every run and on every platform, and `1`, `1.0` and `1e0` are the same seed; without a seed, one is drawn per evaluation (`doc/DESIGN.md` 5, 6.3).
- **`resolve-uri`** resolves with libxml2, so it takes URIs, not IRIs: a reference or base with characters outside ASCII raises `FORG0002`. Where libxml2 resolves differently from RFC 3986, as for `..` above the root, the result is libxml2's (`doc/DESIGN.md` 6.3).
- **Documents.** `doc` and `doc-available` ask the resolver of the dynamic context, once per URI and evaluation, and keep its answer for the evaluation. Relative URIs are resolved with libxml2, as for `resolve-uri`, so an IRI with characters outside ASCII raises `FODC0005`. One evaluation asks for at most 1,000 different URIs, and each call of the resolver counts 1,000 steps (`doc/DESIGN.md` 6.3, 7.3). There is no collection resolver: `collection` and `uri-collection` raise `FODC0002`. These functions behave as F&O 3.1 defines them at every level, so `collection` raises `FODC0002` also where F&O 1.0 named `FODC0004`, and `doc-available` returns false for an argument that isn't a URI also where F&O 1.0 and 3.0 named `FODC0005` (`doc/DESIGN.md` 5.1, 6.3).
- **Built trees.** `analyze-string`, `json-to-xml`, `parse-xml` and `parse-xml-fragment` build a new tree on every call, so two calls never give the same node. A result holds the trees of its nodes: they outlive the expression and the dynamic context, and are freed with the last sequence that holds one of their nodes, which the application must neither change nor free (`doc/DESIGN.md` 4.6, 8).
- **`parse-xml`** never reads anything outside its string: no external DTD, no external entity, whatever libxml2 version or global entity loader is in place, and a reference to an undeclared or external entity raises `FODC0006`. Entities of the internal subset are expanded, and its attribute defaults and IDs apply; nothing is validated. The string is parsed as the characters it is, whatever its encoding declaration says. libxml2's limits on nesting, 256 elements, and on entity expansion hold, and past them the error is `FODC0006` (`doc/DESIGN.md` 6.3, 7.3).
- **`analyze-string`** writes its elements with the fn namespace as the default namespace, and nests a group in the nearest enclosing group whose last capture contains its own, as Saxon does (`doc/DESIGN.md` 6.4).
- **`json-to-xml` and `xml-to-json`.** `validate: true` raises `FOJS0004`, as the library isn't schema-aware. `xml-to-json` with `indent` writes Saxon's layout, and escapes the solidus only in content marked `escaped`, as F&O 3.1, 17.5.4 says, where Saxon escapes it everywhere (`doc/DESIGN.md` 6.3).
- **IDs.** `id`, `element-with-id` and `idref` know `xml:id` and the attributes a DTD declares as ID, IDREF or IDREFS, as libxml2 does; nothing is typed by a schema, so `element-with-id` is `id`, and `nilled` is false for every element (`doc/DESIGN.md` 4.5).
- **Casts.** `cast` and `castable` cover every built-in atomic type. A string cast to `xs:QName` takes its prefix from the namespaces of the static context, also when the string is only known at run time, as in `xs:QName(string(@ref))`; XPath 2.0 casts only a string literal (`doc/DESIGN.md` 4.2). `xs:NOTATION` is abstract, so a cast to it is a static error. Casting an `xs:double` or `xs:float` to `xs:decimal` gives the exact value of the binary number, so `xs:decimal(0.1e0)` is `0.1000000000000000055511151231257827021181583404541015625` (`doc/DESIGN.md` 4.2).
- **Date, time and duration values.** They are cast, compared with the value and general comparisons, and handled by `distinct-values`, `index-of`, `deep-equal`, `min` and `max`. Fractional seconds beyond nanoseconds are truncated, and a timezone beyond ±14:00 is an invalid value, as XML Schema 1.1 says (`doc/DESIGN.md` 4.2).
- **Date and duration arithmetic.** The arithmetic operators take these values as F&O 3.1, 8.4 and 9.7 define, and `sum` and `avg` add up durations. Adding months pins the day to the end of a shorter month. A dayTimeDuration multiplied or divided by a number is truncated to the nanosecond, and a yearMonthDuration is rounded to the month. A duration divided by a duration gives an `xs:decimal` with 20 digits after the point. A result beyond the limits raises `FODT0001` or `FODT0002` and never wraps around (`doc/DESIGN.md` 4.2).
- **Date and time functions.** They take the local value apart, never normalized to UTC, combine a date and a time, and adjust to a timezone, raising `FODT0003` for one beyond ±14:00 or not in whole minutes.
- **The clock.** `current-dateTime()` is an `xs:dateTimeStamp` with the microseconds of the system clock, read once per evaluation, in the implicit timezone.
- **Higher-order functions** are evaluated eagerly, as everything else is: `for-each`, `filter` and `for-each-pair` call their function for every item, so `for-each((1, 0), function($x) { 1 idiv $x })[1]` raises `FOAR0001` where a lazy processor may return 1. A function argument of the wrong arity is an error also for empty input. `sort` is stable, puts an empty key first, then NaN, and raises `XPTY0004` only for two keys it compares whose types have no order, such as two `xs:duration` values; an unknown collation is `FOCH0002` also for empty input (`doc/DESIGN.md` 6.3, 7.1).
- **Maps.** Keys are compared as `op:same-key` defines: strings by codepoints, never with a collation, and numbers by exact value, so 1 and 1.0e0 are one key and 0.1 and 0.1e0 are two. A date or time with a timezone is compared by its instant, so `xs:time('23:00:00-01:00')` and `xs:time('00:00:00Z')` are two keys, where Saxon finds one. The order of `map:keys`, `?*` and `map:for-each` comes from a fixed hash: the same in every run and on every platform, but neither the order of insertion nor Saxon's. `map:put` replaces the key too, and `map:merge` keeps the first key for `use-first` and `use-any`, the last for `use-last` and `combine`. A partial application or a coercion of a map makes a function item that is not a map, and `deep-equal` of a map and another function item raises `FOTY0015` (`doc/DESIGN.md` 4.1, 6.3).
- **Arrays.** An array is atomized member by member, at any depth, so `[1] = 1` is true and `[1, 2] + 1` raises `XPTY0004`; it has no string value and no effective boolean value. `map:find` visits the entries of a map in the order of `map:keys`, which is not Saxon's. As for maps, a coerced array is no longer an array, and its members are checked when it is called, not when it is coerced. Changing one member of an array copies the list of its members, so building a large array with `array:append` in a loop is quadratic, and the step limit bounds it (`doc/DESIGN.md` 4.1, 6.3, 7.3).
- **`parse-ietf-date`,** at XPath 3.1, reads the date formats of F&O 3.1, 9.9.1 and keeps the timezone they give.
- **Formatting.** `format-integer` handles decimal digit patterns with grouping of any size and every Unicode digit family, letters, Roman numerals up to 9999, English words up to 10^36 − 1, ordinals, Greek letters and the enclosed digits ①, ⑴ and ⒈; anything else, and a number outside a sequence's range, is written with digits. `format-date`, `format-time` and `format-dateTime` support every component and width rule of F&O 3.1, 9.8.4, with fractional seconds to the nanosecond. The limits: **English only**, so another language gets English names after the prefix `[Language: en]`; **Gregorian and ISO calendars only**, so another calendar gets `[Calendar: AD]`; and **no timezone database**, so the place argument changes nothing and `[ZN]` gives the numeric offset (`doc/DESIGN.md` 4.2). A semicolon in a date marker is an error unless the marker's picture has digits: the ordinal is `[D1o]`, not `[D1;o]`.
- **`format-number`** follows F&O 3.1, 4.7 with the decimal formats the application declares (see Usage). Decimals are formatted exactly at any size; a double or float is first turned into the decimal with the fewest digits that reads back as it, so `format-number(2.675e0, '0.00')` is `2.68` and `xs:float('0.1')` shows as `0.1`. Percent and per-mille multiply in the type of the value, so a double can overflow to infinity. The 3.1 rules apply at XPath 3.0 too, as QT3 expects, except that 3.0 has no exponent separator, so there `e` is an ordinary character (`doc/DESIGN.md` 4.2).

`qt3run -e` evaluates each test and checks its assertions; tests that need anything not implemented yet, a collection among them, are "not judged" rather than failed. Each test gets the static base URI the catalog gives it, the `file:` URI of the file that holds its expression unless its environment declares another, and a document resolver that serves the sources of its environment and the files of the test suite, and nothing else; a text resolver serves the resources of its environment and the files of the test suite in the same way. Against the same commit:

| Spec | Passed | Failed | Not judged |
|---|---|---|---|
| XPath 2.0 | 15,174 | 4 (all known) | 114 |
| XPath 3.0 | 19,107 | 8 (all known) | 258 |
| XPath 3.1 | 21,565 | 63 (all known) | 372 |

The failures are the known one above, two ranges of millions of integers beyond 64 bits, which hit the sequence length limit (`doc/DESIGN.md` 4.1), and at 2.0 and 3.0 `fn-error/K-ErrorFunc-4` and `fn-string-join/fn-string-join-27`: `fn:error(())` raises FOER0000 as F&O 3.1 defines it, while F&O 1.0 and 3.0 required a QName, and `fn:string-join` takes any atomic values as in F&O 3.1, while F&O 1.0 and 3.0 took strings only, so the tests expect XPTY0004 there; the 3.1 signatures apply at every level (`doc/DESIGN.md` 6.3). At 3.0 and 3.1, `fn-resolve-uri/fn-resolve-uri-30` resolves an IRI with characters outside ASCII, which libxml2 doesn't parse (`doc/DESIGN.md` 6.3), and `fn-format-date/format-date-011` expects 30 January 2006 in the fifth week of January, where F&O 3.1, 9.8.4.8 puts each week in the month of its Thursday, which is 2 February, so in the first week of February (`doc/DESIGN.md` 4.2); `qt3/known-failures-*.txt` lists it as a failure of evaluation only (`eval:`), which compile-only mode leaves out. At 3.0 and 3.1, `fn-parse-xml/parse-xml-010` reads an external entity, which `fn:parse-xml` never does: it reads nothing outside its string (`doc/DESIGN.md` 6.3). At 3.1, `fn-xml-to-json/xml-to-json-017` expects `/` written as `\/`, which F&O 3.1, 17.5.4 asks for only in strings marked as escaped. The other 56 failures at 3.1 use UCA collations with tailorings such as `strength=primary` or `numeric=yes`: without a UCA implementation they fall back to the codepoint collation, as F&O 3.1, 5.3.3 allows (`doc/DESIGN.md` 5), so the results differ from the expected ones. CI runs this as a report, which doesn't fail the pipeline yet. It also evaluates every test a second time without constant folding and path rewrites (`qt3run -e -c`), and any test whose outcome differs fails the pipeline.

To run it yourself, check out the test suite at the same commit and pass its directory to Meson. `meson test --suite qt3` then runs all three levels:

```sh
git clone https://github.com/w3c/qt3tests.git
git -C qt3tests checkout 201a6e466940cdfc727f4babfedcde5332b9f578
meson setup build -Dqt3=$PWD/qt3tests
meson test -C build --suite qt3
```

`build/qt3/qt3run -s XP31 -v qt3tests/catalog.xml` shows each failing expression with the expected and actual result, `-t PREFIX` limits the run to test sets whose name starts with `PREFIX`, and `-e` evaluates. With CMake, set `-DXP3_QT3_DIR=...`.

Failures that are accepted for now are listed in `qt3/known-failures-XP20.txt`, `-XP30.txt` and `-XP31.txt`, one `test-set/test-case` per line. Any failure not listed there fails the run. So does a listed test that now passes, which must then be removed from the list, so the lists stay accurate.

### Fuzzing

There are two libFuzzer targets. In both, the input's first byte selects the language level, the next two inject an allocation failure at that position, and the rest is the expression.

- `fuzz/xp3parse.c` compiles the expression, so it covers the parser and static analysis, and through constant folding also the evaluator.
- `fuzz/xp3eval.c` evaluates it against a fixed document with every kind of node, and is differential: each input is compiled with and without optimizing, and the two must give the same result, so a folding or path-order bug can't hide. Its first byte also selects the context node.

Both abort when a library contract breaks (no expression and no error, an injected failure not reported as `NO_MEMORY`, a variable slot out of range, or the two evaluations disagreeing); the sanitizers catch the rest. Each file also builds as a replay driver with any compiler, so `meson test` runs the seed corpora in `fuzz/seed/` and `fuzz/seed-eval/` as regression tests everywhere, and every crash the fuzzers find becomes a seed.

Apple's clang ships without the libFuzzer runtime, so real fuzzing runs on Linux. Locally:

```sh
sh .gitlab-ci/run-local.sh fuzz        # 2 minutes each; FUZZ_SECONDS=3600 for longer
```

or natively with clang and compiler-rt:

```sh
CC=clang meson setup build-fuzz -Dfuzzer=true -Db_sanitize=address,undefined -Db_lundef=false
meson compile -C build-fuzz
mkdir corpus && cp fuzz/seed/* corpus
./build-fuzz/fuzz/xp3parse-fuzz -dict=fuzz/xp3.dict -max_len=10000 corpus
```

For the evaluation fuzzer, build `xp3eval-fuzz` the same way and seed it from `fuzz/seed-eval/`. The `fuzz` CI job runs both for two minutes each on every pipeline, and keeps any crash inputs as artifacts. The manual `fuzz:long` job runs them for 50 minutes each on demand, in a child pipeline that the pipeline itself doesn't wait for.

For long runs, such as overnight, run both fuzzers in Docker with the machine kept awake, here for 8 hours each. Each writes its log and any crash inputs to its folder; `fuzz.log` ends in `exit=0` when nothing was found.

```sh
# macOS
caffeinate -i -s sh .gitlab-ci/fuzz-long.sh parse 28800 fuzz-out/parse &
caffeinate -i -s sh .gitlab-ci/fuzz-long.sh eval 28800 fuzz-out/eval &

# Linux
systemd-inhibit --what=sleep sh .gitlab-ci/fuzz-long.sh parse 28800 fuzz-out/parse &
systemd-inhibit --what=sleep sh .gitlab-ci/fuzz-long.sh eval 28800 fuzz-out/eval &

# Windows: in a WSL2 shell, with Docker Desktop running
sh .gitlab-ci/fuzz-long.sh parse 28800 fuzz-out/parse &
sh .gitlab-ci/fuzz-long.sh eval 28800 fuzz-out/eval &
```

On Windows, keep the machine awake on the Windows side, because `systemd-inhibit` in WSL2 only affects the WSL virtual machine: turn on PowerToys Awake for the night, or set `powercfg /change standby-timeout-ac 0` and restore the previous value afterwards. These runs fuzz the Linux build in a container on every system; fuzzing the native Windows build (MSVC, clang-cl) comes with the Windows CI jobs.

The `clang:tsan` job runs the tests under ThreadSanitizer, among them `testthreads`, where several threads evaluate one compiled expression at once.

Every CI pipeline runs the `qt3` job: it fetches QT3 at the pinned commit, runs all three levels under AddressSanitizer and UndefinedBehaviorSanitizer, and ends its log with the pass rate of each level. To use a newer QT3, update the commit in `.gitlab-ci.yml`, `.gitlab-ci/run-local.sh` and this section together.

The `coverage` job measures line coverage of the library sources over the unit tests, the replayed fuzz corpus and the QT3 run, with gcov and [gcovr](https://gcovr.com/). GitLab shows the percentage on the pipeline and the merge request, and marks covered and uncovered lines in merge request diffs; the full HTML report is kept as a job artifact. To produce it locally: `COVERAGE_OUT=coverage-report sh .gitlab-ci/run-local.sh coverage`, then open `coverage-report/coverage/index.html`.

The code follows libxml2's style. No formatter can reproduce it (clang-format cannot keep `return(x)`, for example), so the `style` job checks the mechanical rules instead: at most 79 columns, no tabs or trailing whitespace, no `//` comments, and `return(x)`. Run it before pushing with `python3 .gitlab-ci/check-style.py`. The `.editorconfig` sets up editors to match.

## Building the project

Requirements: Meson 1.3 or later, Ninja, a C99 compiler and libxml2 2.9 or later. Doxygen is optional, for the API documentation. CMake 3.18 or later can be used instead of Meson.

The code is C99, with no variable-length arrays and no compiler extensions.

### macOS

Install the tools and a current libxml2 with Homebrew:

```sh
brew install meson ninja libxml2 doxygen
```

Then build and test:

```sh
export PKG_CONFIG_PATH="$(brew --prefix)/opt/libxml2/lib/pkgconfig"   # Homebrew libxml2, not macOS's 2.9.13

meson setup build            # once
meson compile -C build       # build
meson test -C build          # run tests
```

### Linux

Install the compiler, the build tools and the libxml2 development package.

Debian and Ubuntu:

```sh
sudo apt install build-essential meson ninja-build pkg-config libxml2-dev doxygen
```

Fedora:

```sh
sudo dnf install gcc meson ninja-build pkgconf-pkg-config libxml2-devel doxygen
```

If your distribution's Meson is older than 1.3 (for example Debian 12 or Ubuntu 22.04), install a current one with `pipx install meson`.

Then build and test:

```sh
meson setup build
meson compile -C build
meson test -C build
```

### Windows

Two CI jobs build and test on Windows, by themselves on `test` and `main` and by hand on other branches: `mingw` in MSYS2 UCRT64 and `msvc` with Visual Studio 2019, both as shown below.

**MSYS2 (MinGW).** In the MSYS2 UCRT64 shell:

```sh
pacman -S mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-meson mingw-w64-ucrt-x86_64-ninja \
          mingw-w64-ucrt-x86_64-pkgconf mingw-w64-ucrt-x86_64-libxml2

meson setup build
meson compile -C build
meson test -C build
```

On Windows on ARM, use the CLANGARM64 shell and the `mingw-w64-clang-aarch64-` packages instead.

**Visual Studio (MSVC).** In a Developer PowerShell or Developer Command Prompt, get libxml2 from [vcpkg](https://vcpkg.io) and build with CMake:

```powershell
vcpkg install libxml2:x64-windows

cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake"
cmake --build build --config Release
ctest --test-dir build -C Release
```

MSVC has no separate C99 mode. Meson builds with C11 there, and CMake uses MSVC's default C mode.

### API documentation

With Doxygen installed, configure with `meson setup build -Ddocs=enabled`. The HTML ends up in `build/doc/html/`. With CMake, pass `-DXP3_BUILD_DOCS=ON`.

### CMake

CMake works on every platform:

```sh
cmake -S . -B build-cmake            # on macOS add -DCMAKE_PREFIX_PATH="$(brew --prefix)/opt/libxml2"
cmake --build build-cmake
ctest --test-dir build-cmake
```

### Installing

`meson install` installs the library, its headers, `libxpath3.pc`, the `xpath3` tool and its manual page under the prefix, `/usr/local` unless `meson setup` is given `--prefix`. Use a release build for an installed copy.

**Linux and macOS, library and tool:**

```sh
meson setup build-release --buildtype=release        # macOS: with PKG_CONFIG_PATH as above
meson compile -C build-release
sudo meson install -C build-release
sudo ldconfig                                        # Linux only
```

`/usr/local/bin` is on the `PATH` of most systems, so `xpath3` and `man xpath3` then work from any shell. On Linux the program finds `libxpath3.so` through the dynamic linker, which is why `ldconfig` runs after installing. Some distributions, Fedora among them, don't search `/usr/local/lib64`. There, either add it with `echo /usr/local/lib64 | sudo tee /etc/ld.so.conf.d/local.conf && sudo ldconfig`, or install with `--prefix=/usr`, where packages put their files. On macOS the program records where the library was installed, so nothing more is needed.

**Linux and macOS, only the tool:** link the library into the program. `xpath3` then needs only libxml2 at run time, and it can live anywhere, even without root:

```sh
meson setup build-tool --buildtype=release -Ddefault_library=static
meson compile -C build-tool
meson install -C build-tool --tags runtime,man                 # into /usr/local, with sudo
# or into your home directory, if ~/.local/bin is on your PATH:
meson setup build-tool --reconfigure --prefix="$HOME/.local"
meson install -C build-tool --tags runtime,man
```

**Windows, MSYS2:** in the UCRT64 shell, install into the environment's own prefix. `xpath3.exe` and `libxpath3-0.dll` go to `/ucrt64/bin`, next to libxml2's DLL and already on the shell's `PATH`:

```sh
meson setup build-release --buildtype=release --prefix=/ucrt64
meson compile -C build-release
meson install -C build-release
```

To run `xpath3` from PowerShell or the Command Prompt as well, add `C:\msys64\ucrt64\bin` to your user `Path`, in Settings under "Edit environment variables for your account".

**Windows, Visual Studio:** install into a directory of your choice, then make libxml2's DLLs from vcpkg available to it:

```powershell
cmake --install build --config Release --prefix C:\Tools\libxpath3
Copy-Item "$env:VCPKG_ROOT\installed\x64-windows\bin\*.dll" C:\Tools\libxpath3\bin
[Environment]::SetEnvironmentVariable("Path", [Environment]::GetEnvironmentVariable("Path", "User") + ";C:\Tools\libxpath3\bin", "User")
```

`bin` then holds `xpath3.exe` and `xpath3.dll`, and copying libxml2's DLLs next to them means the tool runs from any new shell without vcpkg on the `PATH`. A new terminal picks up the changed `Path`.

## Versions

libxpath3 follows [semantic versioning](https://semver.org/). Until 1.0.0, each release adds a part of the language as a new minor version, 0.6, 0.7 and so on, and may change the API and the ABI. A program built against one 0.x release must be rebuilt for the next, and [NEWS](NEWS) lists what is incompatible. There are no patch releases before 1.0.0: a fix comes with the next release.

From 1.0.0 the usual rules apply: a patch release only fixes bugs, a minor release adds to the API without breaking it, and only a major release breaks it.

## Specifications

- [XML Path Language (XPath) 3.1](https://www.w3.org/TR/xpath-31/)
- [XPath and XQuery Functions and Operators 3.1](https://www.w3.org/TR/xpath-functions-31/)
- [XQuery and XPath Data Model 3.1](https://www.w3.org/TR/xpath-datamodel-31/)

## Contributing

Development happens on GNOME GitLab. Issues and merge requests go to https://gitlab.gnome.org/mutantkeyboard/libxpath3.

Merge requests target the `develop` branch. `develop` is merged into `test` for testing, and `main` gets releases.

The GitHub copy is a read-only mirror, so please open issues and merge requests on GNOME GitLab.

Related upstream discussions:

- [libxml2#31](https://gitlab.gnome.org/GNOME/libxml2/-/issues/31): XPath 3.0/3.1 support in libxml2
- [libxslt#153](https://gitlab.gnome.org/GNOME/libxslt/-/issues/153): XSLT 2.0 and 3.0 support in libxslt

## Licence

MIT. See [COPYING](COPYING).

`codegen/unicode.inc` is derived from the Unicode Character Database, under the Unicode License v3 (see [COPYING](COPYING)).

The two regular expression matchers in `xp3regex.c` are adapted from [re1](https://github.com/rsc/re1) by Russ Cox, under its BSD-3 licence (see [COPYING](COPYING)).
