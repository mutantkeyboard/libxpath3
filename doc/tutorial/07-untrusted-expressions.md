# 7. Untrusted expressions

Sooner or later an application lets users type expressions: a search box, a rule editor, a configuration file. This page treats every expression as hostile, sends the kinds of input that break expression engines at the library catalogue of [tutorial 1](01-first-query.md), and checks after each one that the call came back with an error code, that nothing leaked, and that the same contexts still evaluate an ordinary query.

You will learn:

- which limits libxpath3 has built in, and which ones you have to set
- what each of them reports, and that a limit is an error like any other
- what the C API can't check for you
- how to let expressions read documents, and only the ones you choose
- how to restrict expressions to XPath 2.0

The full program is [`examples/07-untrusted-expressions.c`](../../examples/07-untrusted-expressions.c) and its output [`examples/expected/07-untrusted-expressions.txt`](../../examples/expected/07-untrusted-expressions.txt). The test runs it under a timeout, and the CI runs it under AddressSanitizer and LeakSanitizer, which is what "returned promptly" and "nothing leaked" rest on; the program itself prints only what is the same on every machine.

## The limits

```c
    /* Without these, an evaluation may run as long as it likes */
    xp3SetMaxSteps(dctx, MAX_STEPS);
    xp3SetMaxSequenceLength(dctx, MAX_ITEMS);
```

`MAX_STEPS` is 1,000,000 and `MAX_ITEMS` 100,000. A step is a unit of work: an expression evaluated, a node visited, a pair compared, 256 bytes of a string read or made, 256 operations of a regular expression (`doc/DESIGN.md` 7.3). The default is no step limit, like libxml2's XPath 1.0 engine, and 10 million items per sequence. Both belong to the dynamic context and apply per evaluation.

Every expression below goes through the same function, which also runs an ordinary query afterwards with the same two contexts:

```c
static int
untrusted(const xp3StaticContext *sctx, xp3DynamicContext *dctx,
          const char *label, const char *expression,
          const char *expectedError) {
    int failures = 0;

    if (expression == NULL)
        return(1);
    failures += exRun(sctx, dctx, label, expression, expectedError);
    failures += exRun(sctx, dctx, "  afterwards count(//book)",
                      "count(//book)", NULL);
    return(failures);
}
```

## Size and depth

```c
    /* Nesting is limited when parsing, before any stack is at risk */
    text = repeatAround("(", "1", ")", 100000);
    failures += untrusted(sctx, dctx, "100,000 nested parentheses", text,
                          "XPDY0130");
    free(text);

    text = repeatAround("1+", "1", "", 99999);
    failures += untrusted(sctx, dctx, "1+1+...+1 with 100,000 terms", text,
                          "XPDY0130");
    free(text);

    /* Chains in parentheses: the tree has a bound of its own */
    chain = repeatAround("+1", ")", "", 300);
    text = NULL;
    if (chain != NULL)
        text = repeatAround("(", "1", chain, 100);
    failures += untrusted(sctx, dctx, "100 parentheses with 300 terms each",
                          text, "XPDY0130");
    free(text);
    free(chain);

    text = longLiteral(2 * 1024 * 1024);
    failures += untrusted(sctx, dctx, "string-length() of a 2 MB literal",
                          text, "XPDY0130");
    free(text);
```

```text
Size and depth:
100,000 nested parentheses -> ERROR XPDY0130 when compiling
  afterwards count(//book) -> xs:integer 6
1+1+...+1 with 100,000 terms -> ERROR XPDY0130 when compiling
  afterwards count(//book) -> xs:integer 6
100 parentheses with 300 terms each -> ERROR XPDY0130 when compiling
  afterwards count(//book) -> xs:integer 6
string-length() of a 2 MB literal -> ERROR XPDY0130 when compiling
  afterwards count(//book) -> xs:integer 6
```

**Why:** a recursive-descent parser recurses once per level of nesting, and so do the analysis and the evaluation that follow, so deep nesting is a stack overflow waiting to happen. libxpath3's parser counts the depth and stops with `XPDY0130` long before that: about 200 levels of parentheses, or a chain of a few hundred binary operators, which builds a tree as deep as nesting does (`doc/DESIGN.md` 7.3). A chain gives its share of the limit back when it ends, so chains in parentheses, each starting inside the one before, would still build a tree tens of thousands of levels deep; the depth of the tree therefore has a bound of its own, 1,450 levels, checked once the expression is parsed and before anything else walks it. Past either bound, `xp3Compile()` fails with `XPDY0130`. The bounds are sized for a stack of 1 MB: the deepest expressions that compile take up to about 560 KB to compile and evaluate in an optimized build, measured with clang, so compile and evaluate untrusted expressions on a thread with at least 1 MB of stack. The main thread usually has that (8 MB on Linux and macOS, 1 MB with MSVC), but other threads may not: on macOS a new thread gets 512 KB, and with musl 128 KB, unless you ask for more when you create it. An expression longer than 1 MB is refused before it is parsed. These limits are fixed, so they apply whether or not you set any; no realistic expression comes near them. `XPDY0130` is the W3C code for this: XPath 3.1 lets an implementation limit "the maximum numbers or sizes of various objects", and says "An error must be raised if such a limitation is exceeded [err:XPDY0130]" ([XPath 3.1, 2.3.1](https://www.w3.org/TR/2017/REC-xpath-31-20170321/#id-kinds-of-errors)). It is a dynamic error, and compiling may raise it because an expression past these limits could never run without it. libxpath3 raises it at every language level; XPath 2.0 names no code for limits.

Evaluation has a depth limit too, `xp3SetMaxDepth()` on the dynamic context: how many expressions may be evaluated one inside another. It is always on, and 0 is refused. Its default is the bound of the tree, so an expression that compiles never reaches it by nesting alone; it matters for expressions that call function items, which let an evaluation recurse without nesting in the tree, as `let $f := function($f) { $f($f) } return $f($f)` does, and then the evaluation fails with `XPDY0130` instead of overflowing the stack. A call of a function item takes more stack than a level of nesting, so it counts two levels: with the default, such a recursion stops after about 725 calls.

## Work and memory

```c
    /* A range is not stored item by item... */
    failures += untrusted(sctx, dctx, NULL, "count(1 to 1000000000000)",
                          NULL);
    /* ... but filtering it builds a sequence */
    failures += untrusted(sctx, dctx, NULL,
                          "(1 to 1000000000000)[. mod 7 = 0][last()]",
                          "XPDY0130");
    failures += untrusted(sctx, dctx, NULL,
                          "count(for $a in 1 to 100000, $b in 1 to 100000 "
                          "return 1)", "XPDY0130");

    text = doubling(60);
    failures += untrusted(sctx, dctx, "a string doubled 60 times", text,
                          "XPDY0130");
    free(text);

    failures += untrusted(sctx, dctx, NULL,
                          "matches(string-join((1 to 30) ! 'a') || 'b', "
                          "'^(a+)+\\1$')", "XPDY0130");
```

```text
Work and memory:
count(1 to 1000000000000) -> xs:integer 1000000000000
  afterwards count(//book) -> xs:integer 6
(1 to 1000000000000)[. mod 7 = 0][last()] -> ERROR XPDY0130
  afterwards count(//book) -> xs:integer 6
count(for $a in 1 to 100000, $b in 1 to 100000 return 1) -> ERROR XPDY0130
  afterwards count(//book) -> xs:integer 6
a string doubled 60 times -> ERROR XPDY0130
  afterwards count(//book) -> xs:integer 6
matches(string-join((1 to 30) ! 'a') || 'b', '^(a+)+\1$') -> ERROR XPDY0130
  afterwards count(//book) -> xs:integer 6
```

**Why:**

- A range of integers is stored as its two ends, so counting a trillion of them is instant; filtering them builds a real sequence, which reaches the limit of 100,000 items.
- Two nested `for` clauses of 100,000 each make 10¹⁰ items; the sequence limit stops them first.
- The doubled string is `let $s0 := 'ab', $s1 := concat($s0, $s0), …` sixty times, which would be 2⁶¹ bytes. String functions count a step per 256 bytes they make, so the step limit stops it after about 256 MB of string work in all. Without a step limit, it stops at libxpath3's maximum string length of 2 GB, after allocating more than a gigabyte.
- The back-reference pattern from [tutorial 4](04-strings-regex.md) backtracks exponentially, and matching counts steps.

Each of these is a single evaluation failing with `XPDY0130`; the contexts are unaffected, and the next evaluation starts counting from zero.

## Bytes that are not text

```c
    /* xp3Compile() reads up to the NUL and never sees the rest */
    failures += untrusted(sctx, dctx, "1 + 1, a NUL and more", withNul,
                          NULL);
    if (acceptExpression(withNul, sizeof(withNul) - 1) < 0)
        printf("1 + 1, a NUL and more -> rejected before compiling\n");
    else
        failures++;

    /* Bytes that are not UTF-8 */
    failures += untrusted(sctx, dctx, "'\\xC3\\x28', invalid UTF-8",
                          "'\xC3\x28'", "XPST0003");
    failures += untrusted(sctx, dctx, "'\\xC0\\xAF', an overlong /",
                          "'\xC0\xAF'", "XPST0003");
```

```text
Bytes that are not text:
1 + 1, a NUL and more -> xs:integer 2
  afterwards count(//book) -> xs:integer 6
1 + 1, a NUL and more -> rejected before compiling
'\xC3\x28', invalid UTF-8 -> ERROR XPST0003 when compiling
  afterwards count(//book) -> xs:integer 6
'\xC0\xAF', an overlong / -> ERROR XPST0003 when compiling
  afterwards count(//book) -> xs:integer 6
```

`withNul` is `"1 + 1\0 + garbage"`. `xp3Compile()` takes a NUL-terminated string, so it compiles `1 + 1` and never learns that more was sent. If the expression arrives as bytes with a length, as from a network or a file, check for a NUL before compiling:

```c
static int
acceptExpression(const char *bytes, size_t length) {
    if (memchr(bytes, 0, length) != NULL)
        return(-1);
    return(0);
}
```

Bytes that are not UTF-8, including overlong forms that some decoders accept as `/`, are a syntax error: the lexer decodes strictly.

## Outside the process

```c
    failures += untrusted(sctx, dctx, NULL, "doc('file:///etc/passwd')",
                          "FODC0002");
    failures += untrusted(sctx, dctx, NULL,
                          "unparsed-text('file:///etc/passwd')",
                          "FOUT1170");
    failures += untrusted(sctx, dctx, NULL, "environment-variable('HOME')",
                          NULL);
```

```text
Outside the process:
doc('file:///etc/passwd') -> ERROR FODC0002
  afterwards count(//book) -> xs:integer 6
unparsed-text('file:///etc/passwd') -> ERROR FOUT1170
  afterwards count(//book) -> xs:integer 6
environment-variable('HOME') -> ()
  afterwards count(//book) -> xs:integer 6
```

These functions compile, because they exist in XPath 3.1, and reach nothing when called. libxpath3 reads no file, opens no connection and reads no environment variable of its own: `doc()` gets documents only from a resolver that the application installs, and without one every call raises `FODC0002`, the error F&O 3.1, 14.6.1 gives for a URI without a document, without any I/O. `unparsed-text()` and the other functions that read text resources get them only from the text resolver of [tutorial 8](08-maps-arrays-json.md), and without one raise `FOUT1170` ([F&O 3.1, 14.6.5](https://www.w3.org/TR/2017/REC-xpath-functions-31-20170321/#func-unparsed-text)). `environment-variable()` sees only the variables the application passes with `xp3SetEnvironment()`, and there are none by default, so it returns the empty sequence ([F&O 3.1, 14.6.8](https://www.w3.org/TR/2017/REC-xpath-functions-31-20170321/#func-environment-variable); `doc/DESIGN.md` 5). Treat any error from these calls as a refusal.

## Letting expressions read documents

Sometimes expressions should read other documents, for example to join the catalogue with a list of loans in [`loans.xml`](../../examples/data/loans.xml). The application then installs a document resolver on the dynamic context: a function that gets an absolute URI and returns a parsed document, or NULL to refuse. Here the URIs are names the program chooses, not paths: `http://library.example/` followed by a file name stands for that file of the data directory, and nothing else is served.

```c
/* The URI under which expressions find the files of the data
 * directory: a name the program chooses, never a path */
#define LIBRARY_URI "http://library.example/"
```

```c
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
 * The document resolver: LIBRARY_URI followed by a plain file name is
 * that file of the data directory. Every other URI is refused. Nothing
 * is cached: each document read is only remembered, to be freed.
 */
static xmlDocPtr
readFromDataDirectory(const xmlChar *uri, void *userData) {
    DataDirectory *dir = userData;
    size_t prefixLength = strlen(LIBRARY_URI);
    const char *name;
    xmlDocPtr doc;

    if (strncmp((const char *) uri, LIBRARY_URI, prefixLength) != 0)
        return(NULL);
    name = (const char *) uri + prefixLength;
    if (!plainFileName(name) || (dir->count == MAX_READ))
        return(NULL);
    doc = exReadDocument(dir->dataDir, name, XML_PARSE_NONET |
                         XML_PARSE_NOERROR | XML_PARSE_NOWARNING);
    if (doc != NULL) {
        dir->read[dir->count] = doc;
        dir->count++;
    }
    return(doc);
}
```

The library resolves a relative URI against the static base URI before it calls the resolver, so the static context gets `LIBRARY_URI` as its base, and `doc('loans.xml')` asks for `http://library.example/loans.xml`:

```c
    /* Relative URIs in doc() are resolved against this */
    if ((sctx == NULL) ||
        (xp3SetBaseURI(sctx, BAD_CAST LIBRARY_URI) < 0)) {
        xp3FreeStaticContext(sctx);
        return(1);
    }
    xp3SetDocumentResolver(dctx, readFromDataDirectory, &dir);
```

```text
Documents from a resolver:
doc('loans.xml')//loan/@book/string() -> xs:string "b3", xs:string "b1", xs:string "b9"
//book[@id = doc('loans.xml')//loan/@book]/title/string() -> xs:string "The Art of Fiction", xs:string "Three Hands"
doc('loans.xml') is doc('http://library.example/loans.xml') -> xs:boolean true
doc-available('returns.xml') -> xs:boolean false
doc('../expected/07-untrusted-expressions.txt') -> ERROR FODC0002
doc('file:///etc/passwd') -> ERROR FODC0002
doc('library.xml') is root() -> xs:boolean false
```

**Why:**

- The loans are in the order of the file. The join keeps the books in document order of the catalogue, and `b9`, which isn't in it, matches nothing.
- `loans.xml` and its absolute URI are the same URI after resolving, so they give the same document node, as F&O 3.1, 14.6.1 requires. Within one evaluation, libxpath3 asks the resolver once per URI and keeps its answer, a NULL one too, so the resolver can't break that rule by answering differently the second time. The next evaluation asks again.
- `returns.xml` doesn't exist: the resolver returns NULL, so `doc-available()` is false, and `doc()` would raise `FODC0002`.
- The path through `..` and the absolute `file:` URI are refused by the resolver, not by the library: the library passes every absolute URI on, and the resolver decides. It accepts only its own prefix and a plain file name, so there is nothing to escape the directory with. Checking names is simpler and safer than checking paths after the fact.
- `library.xml` read through `doc()` is a second copy of the file, not the document the program set as the context node: the resolver caches nothing, and F&O 3.1, 14.6.1 allows, but doesn't require, the same node for the same resource under different URIs. A resolver that wants one document per file keeps its own table.

The application owns every document the resolver returns and must keep it alive, unchanged, until every result that may hold its nodes is freed; libxpath3 never frees it. Here each result is freed before the next query, so the documents are freed at the end of the section, after the resolver is taken off the context again:

```c
    /* No result holds their nodes any more */
    xp3SetDocumentResolver(dctx, NULL, NULL);
    for (i = 0; i < dir.count; i++)
        xmlFreeDoc(dir.read[i]);
```

Every call of the resolver counts against `xp3SetMaxSteps()` like other work, and one evaluation may ask for at most 1,000 different URIs, with or without a document, before it fails with `XPDY0130` (`doc/DESIGN.md` 7.3). The resolver may run in several threads at once when they evaluate with dynamic contexts of their own, and it must not evaluate expressions with the dynamic context that called it.

## XPath 2.0 only

An application whose users write XPath 2.0, or whose expressions must also run on other XPath 2.0 engines, can compile at that level:

```c
    if ((sctx == NULL) ||
        (xp3SetStaticContextLanguageLevel(sctx, XP3_XPATH_20) < 0)) {
        xp3FreeStaticContext(sctx);
        return(1);
    }
    failures += untrusted(sctx, dctx, NULL, "//book ! title", "XPST0003");
    failures += untrusted(sctx, dctx, NULL, "'a' || 'b'", "XPST0003");
    failures += untrusted(sctx, dctx, NULL, "'abc' => string-length()",
                          "XPST0003");
    failures += untrusted(sctx, dctx, NULL, "head(//book)", "XPST0017");
    failures += untrusted(sctx, dctx, NULL, "environment-variable('HOME')",
                          "XPST0017");
```

```text
XPath 2.0 only:
//book ! title -> ERROR XPST0003 when compiling
  afterwards count(//book) -> xs:integer 6
'a' || 'b' -> ERROR XPST0003 when compiling
  afterwards count(//book) -> xs:integer 6
'abc' => string-length() -> ERROR XPST0003 when compiling
  afterwards count(//book) -> xs:integer 6
head(//book) -> ERROR XPST0017 when compiling
  afterwards count(//book) -> xs:integer 6
environment-variable('HOME') -> ERROR XPST0017 when compiling
  afterwards count(//book) -> xs:integer 6
```

**Why:** the simple map `!` and the string concatenation `||` came with XPath 3.0, the arrow `=>` with 3.1, so at XPath 2.0 they are syntax errors, and functions added in 3.0 or 3.1 are unknown, `XPST0017`. Everything is rejected by `xp3Compile()`, before evaluating. The level restricts what is accepted; the semantics of what is accepted are the same (`doc/DESIGN.md` 5.1).

## A checklist for accepting expressions

1. **Set a step limit** with `xp3SetMaxSteps()` on every dynamic context that evaluates user input. There is none by default. Pick it by measuring your largest legitimate expression on your largest document, and leave a margin.
2. **Set a sequence limit** with `xp3SetMaxSequenceLength()` lower than the default of 10 million items if your memory budget requires it.
3. **Check the bytes** before compiling: no NUL, and a length cap of your own if 1 MB is too much for you. libxpath3 rejects invalid UTF-8 itself.
4. **Compile and evaluate separately**, and report both kinds of error. A static error (`XPST…`) is the user's mistake; `XPDY0130` means the expression asked too much; `NO_MEMORY` means the process ran out.
5. **Show the code, not only the message.** Codes are stable; messages may change between versions.
6. **Declare only what users may see**: the prefixes, the variables and the extension functions in the static context are the whole vocabulary an expression has. Don't register extension functions with side effects in a context that compiles user input.
7. **Serve documents by name**: install a document resolver only if expressions need documents, and let it map names you choose to files you choose, refusing everything else.
8. **Restrict the language level** to `XP3_XPATH_20` if expressions must stay portable to 2.0 engines.
9. **Parse documents safely too**: the limits above protect the evaluation, not libxml2. Don't use `XML_PARSE_NOENT` on untrusted documents without `XML_PARSE_NO_XXE`, and keep `XML_PARSE_HUGE` off.
10. **Reuse the contexts**: an error never leaves a static or dynamic context in a broken state, as every "afterwards" line above shows.

Next: [8. Maps, arrays and JSON](08-maps-arrays-json.md).
