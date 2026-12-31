/*
 * xp3cli.c: the xpath3 command-line tool
 *
 *     xpath3 [OPTION...] EXPRESSION [FILE...]
 *     xpath3 [OPTION...] -f EXPRESSION-FILE [FILE...]
 *
 * compiles one XPath 3.1 expression, evaluates it once per FILE with
 * the document node as the context item, or once without a context
 * item if there is no FILE, and prints the results, one item per line.
 * It uses only the public API of libxpath3 and libxml2; doc/xpath3.1
 * is its manual page.
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

/* getcwd() and fileno() are POSIX, not C99 */
#ifndef _WIN32
  #define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
  #include <direct.h>
  #include <fcntl.h>
  #include <io.h>
  #include <wchar.h>
  #define WIN32_LEAN_AND_MEAN
  #include <windows.h>
  #define fileno _fileno
#else
  #include <unistd.h>
#endif

#include <libxml/parser.h>
#include <libxml/tree.h>
#include <libxml/uri.h>
#include <libxml/xmlmemory.h>
#include <libxml/xmlstring.h>
#include <libxpath3/xpath3.h>

/* The namespace of the standard error codes, such as err:XPST0003 */
#define ERR_NAMESPACE "http://www.w3.org/2005/xqt-errors"

/* The exit statuses: a result, only empty results, an error */
#define STATUS_FOUND 0
#define STATUS_EMPTY 1
#define STATUS_ERROR 2

/*
 * Entities are substituted, because the library needs them substituted
 * (doc/DESIGN.md 4.5), but nothing is read from the network. External
 * entities are refused where libxml2 can refuse them, from 2.13 on;
 * XML_PARSE_NO_XXE is an enum constant, so the version is tested.
 */
#if LIBXML_VERSION >= 21300
  #define PARSE_OPTIONS (XML_PARSE_NOENT | XML_PARSE_NONET | XML_PARSE_NO_XXE)
#else
  #define PARSE_OPTIONS (XML_PARSE_NOENT | XML_PARSE_NONET)
#endif

/* How the items of a result are printed */
typedef enum {
    OUTPUT_XML = 0,
    OUTPUT_TEXT,
    OUTPUT_TYPES
} OutputMode;

/* The documents the resolver read during one evaluation */
typedef struct {
    xmlDocPtr *docs;
    size_t count;
    size_t size;
} DocList;

/* What the command line asks for */
typedef struct {
    xp3StaticContext *sctx;
    xp3DynamicContext *dctx;
    const char *expression;     /* the text, after -f from the file */
    const char *expressionFile;
    char **files;
    int fileCount;
    int text;
    int types;
    int allowDoc;
    int allowEnv;
} Options;

/* What parseArguments() found */
#define ARGS_RUN 0
#define ARGS_DONE 1
#define ARGS_ERROR (-1)

static const char *const helpLines[] = {
    "Usage: xpath3 [OPTION...] EXPRESSION [FILE...]",
    "       xpath3 [OPTION...] -f EXPRESSION-FILE [FILE...]",
    "",
    "Evaluate an XPath 3.1 expression once per FILE, with the document",
    "node as the context item, or once without a context item if there",
    "is no FILE, and print each item of the result on a line of its own.",
    "A FILE of - is standard input.",
    "",
    "Options:",
    "  -f, --file FILE             read the expression from FILE",
    "  -n, --namespace PREFIX=URI  declare a namespace prefix",
    "      --default-namespace URI",
    "                              namespace of unprefixed element and",
    "                              type names",
    "      --var NAME=VALUE        bind $NAME to VALUE as xs:untypedAtomic",
    "      --level 2.0|3.0|3.1     language level (default 3.1)",
    "  -t, --text                  print the string value of every item",
    "      --types                 print each item with its type or kind",
    "      --allow-doc             let doc(), json-doc() and the",
    "                              unparsed-text functions read local",
    "                              files",
    "      --allow-env             let environment-variable() read the",
    "                              environment",
    "      --max-steps N           stop an evaluation after N steps",
    "  -h, --help                  print this help and exit",
    "  -V, --version               print the version and exit",
    "      --                      end of options",
    "",
    "Exit status: 0 if a result was not empty, 1 if every result was",
    "empty, 2 on an error.",
    NULL
};

/*
 * Report a mistake on the command line, with the argument it concerns
 * if there is one. Returns ARGS_ERROR.
 */
static int
usageError(const char *message, const char *arg) {
    if (arg != NULL)
        fprintf(stderr, "xpath3: %s '%s'\n", message, arg);
    else
        fprintf(stderr, "xpath3: %s\n", message);
    fprintf(stderr, "Try 'xpath3 --help'.\n");
    return(ARGS_ERROR);
}

/*
 * Report an XPath error as "xpath3: [FILE: ]CODE[ at line L, column C]:
 * MESSAGE". Codes outside the standard namespace are written Q{uri}code.
 */
static void
reportError(const char *fileName, const xp3Error *error) {
    const xmlChar *uri;

    fprintf(stderr, "xpath3: ");
    if (fileName != NULL)
        fprintf(stderr, "%s: ", fileName);
    if (error == NULL) {
        fprintf(stderr, "out of memory\n");
        return;
    }
    uri = xp3ErrorNamespace(error);
    if ((uri != NULL) && (!xmlStrEqual(uri, BAD_CAST ERR_NAMESPACE)))
        fprintf(stderr, "Q{%s}", (const char *) uri);
    fprintf(stderr, "%s", (const char *) xp3ErrorCode(error));
    if (xp3ErrorLine(error) > 0)
        fprintf(stderr, " at line %d, column %d", xp3ErrorLine(error),
                xp3ErrorColumn(error));
    if (xp3ErrorMessage(error) != NULL)
        fprintf(stderr, ": %s", (const char *) xp3ErrorMessage(error));
    fprintf(stderr, "\n");
}

/*
 * After an error with a position, print the line of the expression it
 * is on and a caret under its column, both indented by two spaces.
 * Lines and columns are counted as the lexer counts them: a line ends
 * at LF, CR LF or CR, and a column is a character, not a byte. A tab
 * before the column is copied, so that the caret lines up whatever the
 * tab width.
 */
static void
reportPosition(const char *expression, const xp3Error *error) {
    const char *line = expression;
    size_t length;
    size_t i;
    int number;
    int column = 1;

    if ((expression == NULL) || (error == NULL) || (xp3ErrorLine(error) <= 0))
        return;
    for (number = 1; number < xp3ErrorLine(error); number++) {
        line += strcspn(line, "\r\n");
        if (*line == 0)
            return;
        if ((line[0] == '\r') && (line[1] == '\n'))
            line++;
        line++;
    }
    length = strcspn(line, "\r\n");

    fputs("  ", stderr);
    fwrite(line, 1, length, stderr);
    fputs("\n  ", stderr);
    for (i = 0; i < length; i++) {
        unsigned char c = (unsigned char) line[i];

        /* UTF-8 continuation bytes */
        if ((c & 0xC0) == 0x80)
            continue;
        if (column >= xp3ErrorColumn(error))
            break;
        putc((c == '\t') ? '\t' : ' ', stderr);
        column++;
    }
    fputs("^\n", stderr);
}

/*
 * Copy the part of "NAME=VALUE" before the '=' and point value after
 * it. Returns the copy, to be freed with xmlFree(), or NULL if there
 * is no '=' or memory ran out (*value is NULL then if there is no '=').
 */
static xmlChar *
splitAssignment(const char *arg, const char **value) {
    const char *equals = strchr(arg, '=');

    *value = NULL;
    if (equals == NULL)
        return(NULL);
    *value = equals + 1;
    return(xmlStrndup(BAD_CAST arg, (int) (equals - arg)));
}

static int
declareNamespace(Options *opt, const char *arg) {
    const char *uri;
    xmlChar *prefix = splitAssignment(arg, &uri);
    int ret = ARGS_RUN;

    if (uri == NULL)
        return(usageError("expected PREFIX=URI, not", arg));
    if (prefix == NULL) {
        reportError(NULL, NULL);
        return(ARGS_ERROR);
    }
    if ((xmlValidateNCName(prefix, 0) != 0) ||
        (xp3DeclareNamespace(opt->sctx, prefix, BAD_CAST uri) < 0))
        ret = usageError("cannot declare the namespace", arg);
    xmlFree(prefix);
    return(ret);
}

/*
 * Declare $NAME and bind it to VALUE as one xs:untypedAtomic, the type
 * of attribute values, so that it compares as a number with numbers
 * and as a string with strings.
 */
static int
bindVariable(Options *opt, const char *arg) {
    const char *value;
    xmlChar *name = splitAssignment(arg, &value);
    xp3Sequence *seq;
    xp3Error *error = NULL;
    const xmlChar *lexical;
    int ret = ARGS_RUN;

    if (value == NULL)
        return(usageError("expected NAME=VALUE, not", arg));
    if (name == NULL) {
        reportError(NULL, NULL);
        return(ARGS_ERROR);
    }
    if (xmlValidateNCName(name, 0) != 0) {
        xmlFree(name);
        return(usageError("invalid variable name in", arg));
    }

    lexical = BAD_CAST value;
    seq = xp3NewAtomicSequence(XP3_TYPE_UNTYPED_ATOMIC, &lexical, 1, &error);
    if (seq == NULL) {
        if (error != NULL)
            reportError(NULL, error);
        else
            usageError("the value is not UTF-8 in", arg);
        ret = ARGS_ERROR;
    } else if ((xp3DeclareVariable(opt->sctx, NULL, name) < 0) ||
               (xp3BindVariable(opt->dctx, NULL, name, seq) < 0)) {
        reportError(NULL, NULL);
        ret = ARGS_ERROR;
    }
    xp3ErrorFree(error);
    xp3FreeSequence(seq);
    xmlFree(name);
    return(ret);
}

/*
 * Parse a number of steps, digits only. Returns 0, or -1 if it isn't
 * one or doesn't fit in 64 bits.
 */
static int
parseSteps(const char *text, uint64_t *steps) {
    uint64_t value = 0;

    if (*text == 0)
        return(-1);
    for (; *text != 0; text++) {
        unsigned digit;

        if ((*text < '0') || (*text > '9'))
            return(-1);
        digit = (unsigned) (*text - '0');
        if (value > (UINT64_MAX - digit) / 10)
            return(-1);
        value = value * 10 + digit;
    }
    *steps = value;
    return(0);
}

static int
setLevel(Options *opt, const char *arg) {
    xp3LanguageLevel level;

    if (strcmp(arg, "2.0") == 0)
        level = XP3_XPATH_20;
    else if (strcmp(arg, "3.0") == 0)
        level = XP3_XPATH_30;
    else if (strcmp(arg, "3.1") == 0)
        level = XP3_XPATH_31;
    else
        return(usageError("expected 2.0, 3.0 or 3.1 as the level, not", arg));
    xp3SetStaticContextLanguageLevel(opt->sctx, level);
    return(ARGS_RUN);
}

/*
 * Apply an option that takes a value. Returns ARGS_RUN, or ARGS_ERROR
 * after reporting why.
 */
static int
valueOption(Options *opt, const char *name, const char *value) {
    uint64_t steps;

    if ((strcmp(name, "-f") == 0) || (strcmp(name, "--file") == 0)) {
        opt->expressionFile = value;
    } else if ((strcmp(name, "-n") == 0) ||
               (strcmp(name, "--namespace") == 0)) {
        return(declareNamespace(opt, value));
    } else if (strcmp(name, "--default-namespace") == 0) {
        if (xp3SetDefaultElementNamespace(opt->sctx, BAD_CAST value) < 0) {
            reportError(NULL, NULL);
            return(ARGS_ERROR);
        }
    } else if (strcmp(name, "--var") == 0) {
        return(bindVariable(opt, value));
    } else if (strcmp(name, "--level") == 0) {
        return(setLevel(opt, value));
    } else {
        if (parseSteps(value, &steps) < 0)
            return(usageError("expected a number of steps, not", value));
        xp3SetMaxSteps(opt->dctx, steps);
    }
    return(ARGS_RUN);
}

static int
takesValue(const char *arg) {
    static const char *const names[] = {
        "-f", "--file", "-n", "--namespace", "--default-namespace", "--var",
        "--level", "--max-steps", NULL
    };
    int i;

    for (i = 0; names[i] != NULL; i++) {
        if (strcmp(arg, names[i]) == 0)
            return(1);
    }
    return(0);
}

static void
printHelp(void) {
    int i;

    for (i = 0; helpLines[i] != NULL; i++)
        printf("%s\n", helpLines[i]);
}

/*
 * Read the options into the contexts, then the expression and the
 * files. Options end at "--" or at the first argument that doesn't
 * start with '-', or is "-" alone.
 */
static int
parseArguments(Options *opt, int argc, char **argv) {
    int i;
    int stdinCount = 0;
    int ret;

    for (i = 1; i < argc; i++) {
        const char *arg = argv[i];

        if ((arg[0] != '-') || (arg[1] == 0))
            break;
        if (strcmp(arg, "--") == 0) {
            i++;
            break;
        }
        if ((strcmp(arg, "-h") == 0) || (strcmp(arg, "--help") == 0)) {
            printHelp();
            return(ARGS_DONE);
        }
        if ((strcmp(arg, "-V") == 0) || (strcmp(arg, "--version") == 0)) {
            printf("xpath3 (libxpath3) %s\n", xp3GetVersion());
            return(ARGS_DONE);
        }
        if ((strcmp(arg, "-t") == 0) || (strcmp(arg, "--text") == 0)) {
            opt->text = 1;
        } else if (strcmp(arg, "--types") == 0) {
            opt->types = 1;
        } else if (strcmp(arg, "--allow-doc") == 0) {
            opt->allowDoc = 1;
        } else if (strcmp(arg, "--allow-env") == 0) {
            opt->allowEnv = 1;
        } else if (takesValue(arg)) {
            if (i + 1 >= argc)
                return(usageError("missing value for", arg));
            i++;
            ret = valueOption(opt, arg, argv[i]);
            if (ret != ARGS_RUN)
                return(ret);
        } else {
            return(usageError("unknown option", arg));
        }
    }

    if (opt->text && opt->types)
        return(usageError("--text and --types exclude each other", NULL));
    if (opt->expressionFile == NULL) {
        if (i >= argc)
            return(usageError("missing EXPRESSION", NULL));
        opt->expression = argv[i];
        i++;
    }
    opt->files = argv + i;
    opt->fileCount = argc - i;
    for (; i < argc; i++) {
        if (strcmp(argv[i], "-") == 0)
            stdinCount++;
    }
    if (stdinCount > 1)
        return(usageError("standard input given more than once", NULL));
    return(ARGS_RUN);
}

/*
 * Read the expression file. xp3Compile() takes a NUL-terminated
 * string, so a NUL in the file would silently end the expression;
 * such a file is refused. Returns the text, to be freed with free(),
 * or NULL after reporting why.
 */
static char *
readExpressionFile(const char *path) {
    FILE *file = fopen(path, "rb");
    size_t size = 4096;
    size_t length = 0;
    size_t got;
    char *text;

    if (file == NULL) {
        fprintf(stderr, "xpath3: %s: ", path);
        perror(NULL);
        return(NULL);
    }
    text = malloc(size);
    while (text != NULL) {
        got = fread(text + length, 1, size - length - 1, file);
        length += got;
        if (length + 1 < size)
            break;
        if (size > SIZE_MAX / 2) {
            free(text);
            text = NULL;
        } else {
            char *bigger = realloc(text, size * 2);

            if (bigger == NULL)
                free(text);
            text = bigger;
            size *= 2;
        }
    }
    if (text == NULL) {
        fclose(file);
        reportError(path, NULL);
        return(NULL);
    }
    if (ferror(file)) {
        fprintf(stderr, "xpath3: %s: read error\n", path);
        fclose(file);
        free(text);
        return(NULL);
    }
    fclose(file);
    if (memchr(text, 0, length) != NULL) {
        fprintf(stderr, "xpath3: %s: the expression contains a NUL byte\n",
                path);
        free(text);
        return(NULL);
    }
    text[length] = 0;
    return(text);
}

/*
 * Write text with &, < and > escaped, and in an attribute value also
 * the double quote and the whitespace characters that attribute value
 * normalization would turn into spaces.
 */
static void
writeEscaped(const xmlChar *text, int attribute) {
    const xmlChar *cur;

    for (cur = text; *cur != 0; cur++) {
        if (*cur == '&')
            fputs("&amp;", stdout);
        else if (*cur == '<')
            fputs("&lt;", stdout);
        else if (*cur == '>')
            fputs("&gt;", stdout);
        else if (attribute && (*cur == '"'))
            fputs("&quot;", stdout);
        else if (attribute && (*cur == '\n'))
            fputs("&#10;", stdout);
        else if (attribute && (*cur == '\r'))
            fputs("&#13;", stdout);
        else if (attribute && (*cur == '\t'))
            fputs("&#9;", stdout);
        else
            putchar(*cur);
    }
}

/*
 * Write a string escaping control characters as in C, so that each
 * item of --types and of a trace stays on one line.
 */
static void
writeControlsEscaped(FILE *out, const xmlChar *text) {
    const xmlChar *cur;

    for (cur = text; *cur != 0; cur++) {
        if (*cur == '\n')
            fputs("\\n", out);
        else if (*cur == '\r')
            fputs("\\r", out);
        else if (*cur == '\t')
            fputs("\\t", out);
        else if (*cur < 0x20)
            fprintf(out, "\\x%02X", (unsigned) *cur);
        else
            putc(*cur, out);
    }
}

/* The name of an element or attribute as written, with its prefix */
static void
writeNodeName(FILE *out, xmlNodePtr node) {
    if ((node->ns != NULL) && (node->ns->prefix != NULL))
        fprintf(out, "%s:", (const char *) node->ns->prefix);
    fputs((const char *) node->name, out);
}

/*
 * Write the kind of a node as an XPath kind test. A CDATA section is
 * text like any other.
 */
static void
writeNodeKind(FILE *out, xmlNodePtr node) {
    switch (node->type) {
        case XML_DOCUMENT_NODE:
        case XML_HTML_DOCUMENT_NODE:
            fputs("document-node()", out);
            break;
        case XML_ELEMENT_NODE:
            fputs("element(", out);
            writeNodeName(out, node);
            fputs(")", out);
            break;
        case XML_ATTRIBUTE_NODE:
            fputs("attribute(", out);
            writeNodeName(out, node);
            fputs(")", out);
            break;
        case XML_TEXT_NODE:
        case XML_CDATA_SECTION_NODE:
            fputs("text()", out);
            break;
        case XML_COMMENT_NODE:
            fputs("comment()", out);
            break;
        case XML_PI_NODE:
            fprintf(out, "processing-instruction(%s)",
                    (const char *) node->name);
            break;
        default:
            fputs("node()", out);
            break;
    }
}

/* Maps and arrays nested deeper than this are written as map{...} and
 * [...], so that writing one needs a bounded stack */
#define MAX_NESTING 32

static int
writeTypedItem(FILE *out, const xp3Sequence *seq, size_t index);

static int
writeMap(FILE *out, const xp3Sequence *seq, size_t index, int depth);

static int
writeArray(FILE *out, const xp3Sequence *seq, size_t index, int depth);

/* Write a string in double quotes, doubled within it as in an XPath
 * string literal, and control characters escaped as in C */
static void
writeQuoted(FILE *out, const xmlChar *text) {
    const xmlChar *cur;

    putc('"', out);
    for (cur = text; *cur != 0; cur++) {
        if (*cur == '"')
            fputs("\"\"", out);
        else if (*cur == '\n')
            fputs("\\n", out);
        else if (*cur == '\r')
            fputs("\\r", out);
        else if (*cur == '\t')
            fputs("\\t", out);
        else if (*cur < 0x20)
            fprintf(out, "\\x%02X", (unsigned) *cur);
        else
            putc(*cur, out);
    }
    putc('"', out);
}

/*
 * Write an atomic item as an XPath literal: an xs:string quoted, an
 * xs:integer or xs:decimal as it is, and any other value as a call of
 * its constructor function, such as xs:date("2020-01-01"). Returns 0,
 * or -1 if memory ran out.
 */
static int
writeLiteral(FILE *out, const xp3Sequence *seq, size_t index) {
    xp3AtomicType type;
    xmlChar *value;

    type = (xp3AtomicType) xp3SequenceAtomicType(seq, index);
    value = xp3SequenceStringValue(seq, index);
    if (value == NULL)
        return(-1);
    if ((type == XP3_TYPE_INTEGER) || (type == XP3_TYPE_DECIMAL)) {
        fputs((const char *) value, out);
    } else if (type == XP3_TYPE_STRING) {
        writeQuoted(out, value);
    } else {
        fprintf(out, "xs:%s(", (const char *) xp3AtomicTypeName(type));
        writeQuoted(out, value);
        putc(')', out);
    }
    xmlFree(value);
    return(0);
}

/*
 * Write a value in a map or a member of an array: "()" for the empty
 * sequence, its items as literals, maps, arrays and typed nodes, and
 * two or more in parentheses, separated by ", ". Returns 0, or -1 if
 * memory ran out.
 */
static int
writeValue(FILE *out, const xp3Sequence *value, int depth) {
    size_t length = xp3SequenceLength(value);
    size_t i;
    int ret = 0;

    if (length != 1)
        putc('(', out);
    for (i = 0; (ret == 0) && (i < length); i++) {
        int kind = xp3SequenceItemKind(value, i);

        if (i > 0)
            fputs(", ", out);
        if (kind == XP3_ITEM_ATOMIC)
            ret = writeLiteral(out, value, i);
        else if (kind == XP3_ITEM_MAP)
            ret = writeMap(out, value, i, depth + 1);
        else if (kind == XP3_ITEM_ARRAY)
            ret = writeArray(out, value, i, depth + 1);
        else if (kind == XP3_ITEM_NODE)
            ret = writeTypedItem(out, value, i);
        else
            fputs("(a function)", out);
    }
    if (length != 1)
        putc(')', out);
    return(ret);
}

/*
 * The key of a map as a sequence of its own, for xp3SequenceMapGet():
 * made again from the type and the string value, which casting gives
 * back exactly, except for xs:QName, which can't be cast to yet.
 * Returns NULL if it can't be made.
 */
static xp3Sequence *
keySequence(const xp3Sequence *keys, size_t index) {
    xp3AtomicType type;
    xp3Sequence *key;
    xmlChar *value;

    type = (xp3AtomicType) xp3SequenceAtomicType(keys, index);
    value = xp3SequenceStringValue(keys, index);
    if (value == NULL)
        return(NULL);
    key = xp3NewAtomicSequence(type, (const xmlChar **) &value, 1, NULL);
    xmlFree(value);
    return(key);
}

/*
 * Write a map as map{key: value, ...}, keys as literals in the order
 * of map:keys, and values as writeValue() writes them. A value the
 * tool can't look up, that of an xs:QName key, is written as "?".
 * Returns 0, or -1 if memory ran out.
 */
static int
writeMap(FILE *out, const xp3Sequence *seq, size_t index, int depth) {
    xp3Sequence *keys;
    size_t length;
    size_t i;
    int ret = 0;

    if (depth >= MAX_NESTING) {
        fputs("map{...}", out);
        return(0);
    }
    keys = xp3SequenceMapKeys(seq, index);
    if (keys == NULL)
        return(-1);
    length = xp3SequenceLength(keys);
    fputs("map{", out);
    for (i = 0; (ret == 0) && (i < length); i++) {
        xp3Sequence *key;
        xp3Sequence *value = NULL;

        if (i > 0)
            fputs(", ", out);
        ret = writeLiteral(out, keys, i);
        if (ret < 0)
            break;
        fputs(": ", out);
        key = keySequence(keys, i);
        if (key != NULL)
            value = xp3SequenceMapGet(seq, index, key);
        if (value != NULL)
            ret = writeValue(out, value, depth);
        else
            fputs("?", out);
        xp3FreeSequence(key);
        xp3FreeSequence(value);
    }
    fputs("}", out);
    xp3FreeSequence(keys);
    return(ret);
}

/*
 * Write an array as [member, ...], members as writeValue() writes
 * them, so [1, (2, 3), [4], ()]. Returns 0, or -1 if memory ran out.
 */
static int
writeArray(FILE *out, const xp3Sequence *seq, size_t index, int depth) {
    size_t size = 0;
    size_t i;
    int ret = 0;

    if (depth >= MAX_NESTING) {
        fputs("[...]", out);
        return(0);
    }
    if (xp3SequenceArraySize(seq, index, &size) < 0)
        return(-1);
    putc('[', out);
    for (i = 0; (ret == 0) && (i < size); i++) {
        xp3Sequence *member = xp3SequenceArrayMember(seq, index, i);

        if (member == NULL)
            return(-1);
        if (i > 0)
            fputs(", ", out);
        ret = writeValue(out, member, depth);
        xp3FreeSequence(member);
    }
    putc(']', out);
    return(ret);
}

/*
 * Write an item with its kind or type, then its string value, quoted
 * for nodes and string types; a document node has its kind only, and
 * a map or an array is written as writeMap() or writeArray() writes
 * it. Returns 0, or -1 if memory ran out.
 */
static int
writeTypedItem(FILE *out, const xp3Sequence *seq, size_t index) {
    int kind = xp3SequenceItemKind(seq, index);
    xmlChar *value;
    int quote = 1;

    if (kind == XP3_ITEM_NODE) {
        xmlNodePtr node = xp3SequenceNode(seq, index);

        writeNodeKind(out, node);
        if ((node->type == XML_DOCUMENT_NODE) ||
            (node->type == XML_HTML_DOCUMENT_NODE))
            return(0);
        putc(' ', out);
    } else if (kind == XP3_ITEM_ATOMIC) {
        xp3AtomicType type;

        type = (xp3AtomicType) xp3SequenceAtomicType(seq, index);
        fprintf(out, "xs:%s ", (const char *) xp3AtomicTypeName(type));
        if ((type != XP3_TYPE_UNTYPED_ATOMIC) &&
            (type != XP3_TYPE_ANY_URI) &&
            (!xp3AtomicTypeDerivesFrom(type, XP3_TYPE_STRING)))
            quote = 0;
    } else if (kind == XP3_ITEM_MAP) {
        return(writeMap(out, seq, index, 0));
    } else if (kind == XP3_ITEM_ARRAY) {
        return(writeArray(out, seq, index, 0));
    } else {
        fputs("(a function)", out);
        return(0);
    }

    value = xp3SequenceStringValue(seq, index);
    if (value == NULL)
        return(-1);
    if (quote)
        putc('"', out);
    writeControlsEscaped(out, value);
    if (quote)
        putc('"', out);
    xmlFree(value);
    return(0);
}

/*
 * Serialize a node with libxml2, as it is, without indenting. Returns
 * 0, or -1 if memory ran out.
 */
static int
dumpNode(xmlNodePtr node) {
    xmlBufferPtr buf = xmlBufferCreate();

    if (buf == NULL)
        return(-1);
    if (xmlNodeDump(buf, node->doc, node, 0, 0) < 0) {
        xmlBufferFree(buf);
        return(-1);
    }
    fwrite(xmlBufferContent(buf), 1, (size_t) xmlBufferLength(buf), stdout);
    xmlBufferFree(buf);
    return(0);
}

/*
 * Write a node as XML. The children of a document are written one per
 * line, as in a serialized document, without the XML declaration. Text
 * is the XDM text node's string value, which may span several adjacent
 * libxml2 text and CDATA nodes. Returns 0, or -1 if memory ran out.
 */
static int
writeNode(const xp3Sequence *seq, size_t index) {
    xmlNodePtr node = xp3SequenceNode(seq, index);
    xmlNodePtr child;
    xmlChar *value;

    switch (node->type) {
        case XML_DOCUMENT_NODE:
        case XML_HTML_DOCUMENT_NODE:
            for (child = node->children; child != NULL; child = child->next) {
                if (child != node->children)
                    putchar('\n');
                if (dumpNode(child) < 0)
                    return(-1);
            }
            return(0);
        case XML_ELEMENT_NODE:
        case XML_COMMENT_NODE:
        case XML_PI_NODE:
            return(dumpNode(node));
        default:
            break;
    }

    value = xp3SequenceStringValue(seq, index);
    if (value == NULL)
        return(-1);
    if (node->type == XML_ATTRIBUTE_NODE) {
        writeNodeName(stdout, node);
        fputs("=\"", stdout);
        writeEscaped(value, 1);
        putchar('"');
    } else {
        writeEscaped(value, 0);
    }
    xmlFree(value);
    return(0);
}

/*
 * Print one item on a line of its own. Returns 0, or -1 if memory ran
 * out.
 */
static int
printItem(const Options *opt, const xp3Sequence *seq, size_t index) {
    int kind = xp3SequenceItemKind(seq, index);
    int ret = 0;

    if (kind == XP3_ITEM_MAP) {
        ret = writeMap(stdout, seq, index, 0);
    } else if (kind == XP3_ITEM_ARRAY) {
        ret = writeArray(stdout, seq, index, 0);
    } else if ((kind != XP3_ITEM_NODE) && (kind != XP3_ITEM_ATOMIC)) {
        fputs("(a function)", stdout);
    } else if (opt->types) {
        ret = writeTypedItem(stdout, seq, index);
    } else if (opt->text || (kind == XP3_ITEM_ATOMIC)) {
        xmlChar *value = xp3SequenceStringValue(seq, index);

        if (value == NULL)
            return(-1);
        fputs((const char *) value, stdout);
        xmlFree(value);
    } else {
        ret = writeNode(seq, index);
    }
    putchar('\n');
    return(ret);
}

/*
 * The trace function: "trace: LABEL: " and the value as --types writes
 * items, separated by ", ", or "()" if it is empty, on standard error.
 */
static void
traceValue(const xp3Sequence *value, const xmlChar *label,
           void *userData) {
    size_t length = xp3SequenceLength(value);
    size_t i;

    (void) userData;
    fputs("trace: ", stderr);
    if (label != NULL) {
        writeControlsEscaped(stderr, label);
        fputs(": ", stderr);
    }
    if (length == 0)
        fputs("()", stderr);
    for (i = 0; i < length; i++) {
        if (i > 0)
            fputs(", ", stderr);
        if (writeTypedItem(stderr, value, i) < 0) {
            fputs("(out of memory)", stderr);
            break;
        }
    }
    putc('\n', stderr);
}

/*
 * The local file a file: URI of --allow-doc names: parses the URI into
 * *parsed, which the caller frees with xmlFreeURI(), and returns its
 * path, or NULL if the URI doesn't name a local file.
 */
static const char *
localPath(const xmlChar *uri, xmlURIPtr *parsed) {
    xmlURIPtr ret = xmlParseURI((const char *) uri);
    const char *path;

    *parsed = ret;
    if (ret == NULL)
        return(NULL);
    if ((ret->scheme == NULL) ||
        (xmlStrcasecmp(BAD_CAST ret->scheme, BAD_CAST "file") != 0) ||
        ((ret->server != NULL) && (ret->server[0] != 0) &&
         (strcmp(ret->server, "localhost") != 0)) ||
        (ret->path == NULL) || (ret->query != NULL) ||
        (ret->fragment != NULL))
        return(NULL);

    path = ret->path;
#ifdef _WIN32
    /* file:///C:/dir/name.xml has the path /C:/dir/name.xml */
    if ((path[0] == '/') && (path[1] != 0) && (path[2] == ':'))
        path++;
#endif
    return(path);
}

/*
 * The document resolver of --allow-doc: a file: URI names a local file,
 * read with the options of the files on the command line. Each document
 * read is kept in the list until the evaluation's result is freed.
 */
static xmlDocPtr
readLocalDocument(const xmlChar *uri, void *userData) {
    DocList *list = userData;
    xmlURIPtr parsed;
    const char *path = localPath(uri, &parsed);
    xmlDocPtr doc = NULL;

    if (path == NULL)
        goto done;

    if (list->count == list->size) {
        size_t size = 2 * list->size + 4;
        xmlDocPtr *docs = realloc(list->docs, size * sizeof(xmlDocPtr));

        if (docs == NULL)
            goto done;
        list->docs = docs;
        list->size = size;
    }
    doc = xmlReadFile(path, NULL, PARSE_OPTIONS);
    if (doc != NULL)
        list->docs[list->count++] = doc;

done:
    xmlFreeURI(parsed);
    return(doc);
}

/* The largest text resource --allow-doc reads, in bytes: 2 GB, the
 * library's limit on a string. A longer file, or a device or a pipe
 * that never ends, is refused once this much has been read. */
#define MAX_TEXT_SIZE ((size_t) 2147483647)

/*
 * The text resolver of --allow-doc, for fn:json-doc and the
 * unparsed-text functions: a file: URI names a local file, whose bytes
 * are handed over in a buffer of xmlMalloc(), as the library takes
 * them. A file longer than MAX_TEXT_SIZE is refused.
 */
static int
readLocalText(const xmlChar *uri, void *userData, unsigned char **data,
              size_t *size) {
    xmlURIPtr parsed;
    const char *path = localPath(uri, &parsed);
    FILE *file = NULL;
    unsigned char *text = NULL;
    size_t cap = 4096;
    size_t length = 0;
    int ret = -1;

    (void) userData;
    if (path == NULL)
        goto done;
    file = fopen(path, "rb");
    if (file == NULL)
        goto done;
    text = xmlMalloc(cap);
    while (text != NULL) {
        unsigned char *bigger = NULL;

        length += fread(text + length, 1, cap - length, file);
        if (length < cap)
            break;
        /* cap doubles from 4096 to exactly MAX_TEXT_SIZE + 1, so a
         * full buffer of that size means the file is too long */
        if (cap <= MAX_TEXT_SIZE) {
            cap *= 2;
            bigger = xmlRealloc(text, cap);
        }
        if (bigger == NULL)
            xmlFree(text);
        text = bigger;
    }
    if ((text == NULL) || ferror(file)) {
        xmlFree(text);
        goto done;
    }
    *data = text;
    *size = length;
    ret = 0;

done:
    if (file != NULL)
        fclose(file);
    xmlFreeURI(parsed);
    return(ret);
}

static void
freeDocList(DocList *list) {
    size_t i;

    for (i = 0; i < list->count; i++)
        xmlFreeDoc(list->docs[i]);
    list->count = 0;
}

/*
 * The current directory, to be freed with free(), or NULL if it can't
 * be read or memory ran out.
 */
static char *
currentDirectory(void) {
    size_t size;

    for (size = 256; size <= 65536; size *= 2) {
        char *dir = malloc(size);

        if (dir == NULL)
            return(NULL);
#ifdef _WIN32
        if (_getcwd(dir, (int) size) != NULL)
            return(dir);
#else
        if (getcwd(dir, size) != NULL)
            return(dir);
#endif
        free(dir);
    }
    return(NULL);
}

/*
 * add appended to str; NULL if memory ran out, with str freed. Not
 * xmlStrcat(): before libxml2 2.13, when its allocation fails, it
 * returns the old string, and the failure is lost.
 */
static xmlChar *
append(xmlChar *str, const xmlChar *add) {
    size_t strLen = (str == NULL) ? 0 : strlen((const char *) str);
    size_t addLen = strlen((const char *) add);
    xmlChar *joined = xmlRealloc(str, strLen + addLen + 1);

    if (joined == NULL) {
        xmlFree(str);
        return(NULL);
    }
    memcpy(joined + strLen, add, addLen + 1);
    return(joined);
}

/*
 * The current directory as a file: URI ending in '/', the static base
 * URI against which doc() resolves relative URIs. Returns the URI, to
 * be freed with xmlFree(), or NULL if the directory can't be read or
 * memory ran out.
 */
static xmlChar *
currentDirectoryURI(void) {
    char *dir = currentDirectory();
    xmlChar *escaped;
    xmlChar *uri;

    if (dir == NULL)
        return(NULL);

#ifdef _WIN32
    {
        char *cur;

        for (cur = dir; *cur != 0; cur++) {
            if (*cur == '\\')
                *cur = '/';
        }
    }
    uri = xmlStrdup(BAD_CAST "file:///");
#else
    uri = xmlStrdup(BAD_CAST "file://");
#endif
    escaped = xmlURIEscapeStr(BAD_CAST dir, BAD_CAST "/:");
    free(dir);
    if ((uri == NULL) || (escaped == NULL)) {
        xmlFree(uri);
        xmlFree(escaped);
        return(NULL);
    }
    uri = append(uri, escaped);
    xmlFree(escaped);
    if ((uri != NULL) && (uri[xmlStrlen(uri) - 1] != '/'))
        uri = append(uri, BAD_CAST "/");
    return(uri);
}

/*
 * Evaluate the expression once, print the result and free it. fileName
 * is the file of the context document, for error messages, or NULL.
 * Returns 0 if the result was empty, 1 if not, or -1 after reporting an
 * error.
 */
static int
evaluate(const Options *opt, const xp3Expr *expr, const char *fileName) {
    xp3Error *error = NULL;
    xp3Sequence *result;
    size_t length;
    size_t i;

    result = xp3Evaluate(expr, opt->dctx, &error);
    if (result == NULL) {
        reportError(fileName, error);
        reportPosition(opt->expression, error);
        xp3ErrorFree(error);
        return(-1);
    }
    length = xp3SequenceLength(result);
    for (i = 0; i < length; i++) {
        if (printItem(opt, result, i) < 0) {
            reportError(fileName, NULL);
            xp3FreeSequence(result);
            return(-1);
        }
    }
    xp3FreeSequence(result);
    return(length > 0);
}

/*
 * Read a file given on the command line, or standard input for "-".
 * libxml2 reports why it couldn't on standard error.
 */
static xmlDocPtr
readDocument(const char *fileName) {
    if (strcmp(fileName, "-") == 0)
        return(xmlReadFd(fileno(stdin), "-", NULL, PARSE_OPTIONS));
    return(xmlReadFile(fileName, NULL, PARSE_OPTIONS));
}

/*
 * Evaluate the expression once per file, or once without a context
 * item. Returns the exit status.
 */
static int
run(const Options *opt, const xp3Expr *expr, DocList *docs) {
    int found = 0;
    int ret;
    int i;

    if (opt->fileCount == 0) {
        ret = evaluate(opt, expr, NULL);
        freeDocList(docs);
        if (ret < 0)
            return(STATUS_ERROR);
        found = ret;
    }

    for (i = 0; i < opt->fileCount; i++) {
        const char *fileName = opt->files[i];
        xmlDocPtr doc = readDocument(fileName);

        if (doc == NULL)
            return(STATUS_ERROR);
        if (xp3SetContextNode(opt->dctx, (xmlNodePtr) doc) < 0) {
            reportError(fileName, NULL);
            xmlFreeDoc(doc);
            return(STATUS_ERROR);
        }
        ret = evaluate(opt, expr, fileName);
        xp3SetContextNode(opt->dctx, NULL);
        /* No result holds their nodes any more */
        freeDocList(docs);
        xmlFreeDoc(doc);
        if (ret < 0)
            return(STATUS_ERROR);
        if (ret > 0)
            found = 1;
    }
    if (found)
        return(STATUS_FOUND);
    return(STATUS_EMPTY);
}

/*
 * The environment of --allow-env
 *
 * xp3SetEnvironment() refuses the whole list if one entry isn't UTF-8,
 * so the tool leaves out the entries that aren't, and one stray
 * variable doesn't hide all the others from an expression.
 */

/* Free a list of environmentList(); NULL is ignored */
static void
freeEnvironmentList(char **list) {
#ifdef _WIN32
    size_t i;

    for (i = 0; (list != NULL) && (list[i] != NULL); i++)
        free(list[i]);
#endif
    free(list);
}

#ifdef _WIN32

/*
 * On Windows, main's environment is in the code page of the process,
 * so the list is made from the UTF-16 environment of the process
 * instead, each entry converted to UTF-8. An entry that doesn't
 * convert, such as one with a lone surrogate, is left out, and so are
 * the entries whose name starts with '=', the current directories of
 * the drives, which the C runtime leaves out of its environment too.
 * Returns a NULL-terminated array of strings, to free with
 * freeEnvironmentList(), or NULL if memory ran out.
 */
static char **
environmentList(char **envp) {
    wchar_t *block = GetEnvironmentStringsW();
    const wchar_t *entry;
    size_t count = 0;
    size_t kept = 0;
    char **list;

    (void) envp;
    if (block == NULL)
        return(NULL);
    for (entry = block; *entry != 0; entry += wcslen(entry) + 1)
        count++;
    list = malloc((count + 1) * sizeof(*list));
    if (list == NULL)
        goto done;
    for (entry = block; *entry != 0; entry += wcslen(entry) + 1) {
        char *utf8;
        int size;

        if (entry[0] == L'=')
            continue;
        size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, entry, -1,
                                   NULL, 0, NULL, NULL);
        if (size <= 0)
            continue;
        utf8 = malloc((size_t) size);
        if (utf8 == NULL) {
            list[kept] = NULL;
            freeEnvironmentList(list);
            list = NULL;
            goto done;
        }
        if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, entry, -1,
                                utf8, size, NULL, NULL) != size) {
            free(utf8);
            continue;
        }
        list[kept++] = utf8;
    }
    list[kept] = NULL;

done:
    FreeEnvironmentStringsW(block);
    return(list);
}

#else /* !_WIN32 */

/*
 * Whether a string is UTF-8 as the library reads it: no overlong
 * forms, no surrogates and nothing above U+10FFFF (RFC 3629, 3).
 */
static int
isUTF8(const char *str) {
    const unsigned char *cur = (const unsigned char *) str;

    while (*cur != 0) {
        unsigned long c = *cur++;
        unsigned long min;
        int follow;

        if (c < 0x80)
            continue;
        if ((c & 0xE0) == 0xC0) {
            c &= 0x1F;
            min = 0x80;
            follow = 1;
        } else if ((c & 0xF0) == 0xE0) {
            c &= 0x0F;
            min = 0x800;
            follow = 2;
        } else if ((c & 0xF8) == 0xF0) {
            c &= 0x07;
            min = 0x10000;
            follow = 3;
        } else {
            return(0);
        }
        /* The NUL at the end is no continuation byte, so this stops
         * there */
        for (; follow > 0; follow--) {
            if ((*cur & 0xC0) != 0x80)
                return(0);
            c = (c << 6) | (*cur++ & 0x3F);
        }
        if ((c < min) || (c > 0x10FFFF) || ((c >= 0xD800) && (c <= 0xDFFF)))
            return(0);
    }
    return(1);
}

/*
 * The entries of main's environment that are UTF-8. The strings stay
 * main's. Returns a NULL-terminated array, to free with
 * freeEnvironmentList(), or NULL if memory ran out.
 */
static char **
environmentList(char **envp) {
    size_t count = 0;
    size_t kept = 0;
    char **list;
    size_t i;

    while (envp[count] != NULL)
        count++;
    list = malloc((count + 1) * sizeof(*list));
    if (list == NULL)
        return(NULL);
    for (i = 0; i < count; i++) {
        if (isUTF8(envp[i]))
            list[kept++] = envp[i];
    }
    list[kept] = NULL;
    return(list);
}

#endif /* !_WIN32 */

/*
 * Pass the environment to the dynamic context, as --allow-env asks.
 * Returns 0, or -1 if memory ran out.
 */
static int
passEnvironment(xp3DynamicContext *dctx, char **envp) {
    char **list = environmentList(envp);
    int ret = -1;

    /* The library copies the strings */
    if (list != NULL)
        ret = xp3SetEnvironment(dctx, (const char *const *) list);
    freeEnvironmentList(list);
    return(ret);
}

/*
 * The environment comes as main's third argument, which every platform
 * the tool is built on passes: environ would need a declaration of the
 * program's own on POSIX systems, and MSVC deprecates _environ. Windows
 * reads its own instead (environmentList()).
 */
int
main(int argc, char **argv, char **envp) {
    Options opt;
    DocList docs;
    xp3Error *error = NULL;
    xp3Expr *expr = NULL;
    char *fileText = NULL;
    int status = STATUS_ERROR;
    int ret;

#ifdef _WIN32
    /* Line ends stay \n, and documents on standard input stay intact */
    _setmode(_fileno(stdout), _O_BINARY);
    _setmode(_fileno(stdin), _O_BINARY);
#endif

    memset(&opt, 0, sizeof(opt));
    memset(&docs, 0, sizeof(docs));
    opt.sctx = xp3NewStaticContext();
    opt.dctx = xp3NewDynamicContext();
    if ((opt.sctx == NULL) || (opt.dctx == NULL)) {
        reportError(NULL, NULL);
        goto done;
    }

    ret = parseArguments(&opt, argc, argv);
    if (ret == ARGS_DONE)
        status = STATUS_FOUND;
    if (ret != ARGS_RUN)
        goto done;

    if (opt.allowDoc) {
        xmlChar *base = currentDirectoryURI();

        if ((base == NULL) || (xp3SetBaseURI(opt.sctx, base) < 0)) {
            fprintf(stderr, "xpath3: cannot use the current directory "
                    "as the base URI\n");
            xmlFree(base);
            goto done;
        }
        xmlFree(base);
        xp3SetDocumentResolver(opt.dctx, readLocalDocument, &docs);
        xp3SetTextResolver(opt.dctx, readLocalText, NULL);
    }
    if (opt.allowEnv && (passEnvironment(opt.dctx, envp) < 0)) {
        reportError(NULL, NULL);
        goto done;
    }
    xp3SetTraceFunc(opt.dctx, traceValue, NULL);

    if (opt.expressionFile != NULL) {
        fileText = readExpressionFile(opt.expressionFile);
        if (fileText == NULL)
            goto done;
        opt.expression = fileText;
    }
    expr = xp3Compile(opt.sctx, BAD_CAST opt.expression, &error);
    if (expr == NULL) {
        reportError(NULL, error);
        reportPosition(opt.expression, error);
        xp3ErrorFree(error);
        goto done;
    }

    status = run(&opt, expr, &docs);

done:
    xp3FreeExpr(expr);
    xp3FreeDynamicContext(opt.dctx);
    xp3FreeStaticContext(opt.sctx);
    freeDocList(&docs);
    free(docs.docs);
    free(fileText);
    xmlCleanupParser();
    if ((fflush(stdout) != 0) || ferror(stdout)) {
        fprintf(stderr, "xpath3: error writing to standard output\n");
        status = STATUS_ERROR;
    }
    return(status);
}
