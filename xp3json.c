/*
 * xp3json.c: parsing JSON into maps, arrays and atomic values, or XML
 *
 * The parser of fn:parse-json, fn:json-doc and fn:json-to-xml (F&O
 * 3.1, 17.5.1 to 17.5.3,
 * https://www.w3.org/TR/2017/REC-xpath-functions-31-20170321/).
 * It reads a JSON text as RFC 7159, 2 defines it, after one optional
 * byte order mark, and makes an object a map with xs:string keys, an
 * array an array, a string an xs:string, a number an xs:double, true
 * and false xs:boolean values, and null the empty sequence, also as a
 * member of an array or the value of an entry.
 *
 * For fn:json-to-xml, the same parser builds the XML representation of
 * JSON (17.4.2) instead, in a document the caller created: each value
 * becomes an element in the fn namespace, appended to the element of
 * the object or array it is in as soon as it is read, and a member of
 * an object gets its key when it is complete. A number keeps its text.
 * The map builder of an object then holds only the keys, to find
 * duplicates.
 *
 * The parser is iterative: each object or array that is open has a
 * frame on a stack of its own, with the builder of its map or array, so
 * no input reaches the C stack however deep it nests. Each frame counts
 * a level of the evaluation's depth, so a text nested deeper than the
 * limit ends with XPDY0130 (D97), and each value counts a step; the
 * builders count their entries and members as everywhere else (D88,
 * D92).
 *
 * Strings are read in runs: bytes that stay as they are are appended
 * as a block, and only escapes and the characters the options may
 * change are looked at one by one. A number is checked against the
 * JSON grammar first, then converted as the cast from xs:string to
 * xs:double converts it (xp3DoubleParse()), so 1e400 is INF, -0 is
 * negative zero and long digit strings round correctly.
 *
 * Where the spec leaves a choice, the parser does what Saxon-HE 12.5
 * does (D95): what liberal accepts, the form of escapes, and the
 * argument of the fallback function. The escape option defaults to
 * false (D94), which the caller sets.
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <libxml/tree.h>
#include <libxml/xmlmemory.h>
#include <libxml/xmlstring.h>

#include "private/xp3array.h"
#include "private/xp3chars.h"
#include "private/xp3double.h"
#include "private/xp3error.h"
#include "private/xp3func.h"
#include "private/xp3json.h"
#include "private/xp3map.h"
#include "private/xp3tree.h"
#include "private/xp3value.h"

/* What reading a part of the text left: an error, the start of a
 * member of the innermost object or array, or a complete value */
#define XP3_JSON_ERROR (-1)
#define XP3_JSON_MEMBER 0
#define XP3_JSON_VALUE 1

/* Room for a number on the stack; longer ones are copied to the heap */
#define XP3_JSON_NUMBER_BUF 64

/* Room for an escape and a NUL. Only BMP code points are escaped, six
 * characters such as \uD800, but the room is for "\u" and the eight
 * hexadecimal digits of any unsigned int, so that compilers checking
 * snprintf() see that it fits */
#define XP3_JSON_ESCAPE_BUF 12

/* The type the result of the fallback function is converted to */
static const xp3FuncType xp3JsonStringType = {
    XP3_AST_ATOMIC_TYPE, XP3_TYPE_STRING, XP3_OCC_ONE
};

/* An object or array that is open */
typedef struct {
    int isObject;
    xp3MapBuilder map;          /* of an object */
    xp3ArrayBuilder array;      /* of an array */
    xp3Atomic *key;             /* of an object: the key whose value
                                 * comes next, one reference, or NULL */
    xmlNodePtr element;         /* for XML: its map or array element */
} xp3JsonFrame;

typedef struct {
    xp3FuncCall *call;
    const xp3JsonOptions *options;
    const xmlChar *text;
    size_t len;
    size_t pos;                 /* of the next byte to read */
    xp3JsonFrame *frames;       /* the open objects and arrays, the
                                 * innermost last */
    size_t depth;               /* frames in use */
    size_t cap;                 /* frames allocated */
    xp3StrBuf str;              /* the string being read, reused */
    xmlDocPtr doc;              /* for XML: the document built, or NULL
                                 * for maps and arrays */
    xmlNsPtr ns;                /* for XML: the fn namespace, declared
                                 * on the outermost element */
    xmlNodePtr node;            /* for XML: the element of the value
                                 * read last */
} xp3JsonParser;

/*
 * Reading the text
 */

static int
peek(const xp3JsonParser *p) {
    if (p->pos >= p->len)
        return(-1);
    return(p->text[p->pos]);
}

/* Whitespace is exactly space, tab, LF and CR (RFC 7159, 2) */
static void
skipSpace(xp3JsonParser *p) {
    while (p->pos < p->len) {
        xmlChar c = p->text[p->pos];

        if ((c != ' ') && (c != '\t') && (c != '\n') && (c != '\r'))
            break;
        p->pos++;
    }
}

static int
isDigit(int c) {
    return((c >= '0') && (c <= '9'));
}

/* Move past a run of digits and return their number */
static size_t
skipDigits(xp3JsonParser *p) {
    size_t start = p->pos;

    while (isDigit(peek(p)))
        p->pos++;
    return(p->pos - start);
}

/*
 * Record FOJS0001 at the current position, with its line and column,
 * both from 1, the column in characters, and what was expected there.
 */
static void
syntaxError(xp3JsonParser *p, const char *expected) {
    unsigned long line = 1;
    unsigned long column = 1;
    size_t i;

    for (i = 0; i < p->pos; i++) {
        if (p->text[i] == '\n') {
            line++;
            column = 1;
        } else if ((p->text[i] & 0xC0) != 0x80) {
            column++;
        }
    }
    if (p->pos >= p->len)
        xp3FuncError(p->call, XP3_ERR_FOJS0001, "invalid JSON at line %lu, "
                     "column %lu: %s, found the end of the text", line,
                     column, expected);
    else
        xp3FuncError(p->call, XP3_ERR_FOJS0001, "invalid JSON at line %lu, "
                     "column %lu: %s", line, column, expected);
}

/*
 * Strings
 */

static int
append(xp3JsonParser *p, const xmlChar *bytes, size_t len) {
    return(xp3StrBufAppend(p->call, &p->str, bytes, len));
}

/*
 * The special characters of the escape option (F&O 3.1, 17.5.1): U+0000
 * to U+001F, U+007F to U+009F, the backslash and every code point that
 * is not an XML 1.0 character, unpaired surrogates included. Characters
 * outside the BMP are XML characters, so they are never special.
 */
static int
isSpecial(int c) {
    return((c <= 0x1F) || ((c >= 0x7F) && (c <= 0x9F)) || (c == '\\') ||
           !xp3IsXmlChar(c));
}

/*
 * The escape of a code point: the two-character form if JSON has one
 * and shortForm is set, otherwise \uXXXX in upper case (D95). out has
 * room for XP3_JSON_ESCAPE_BUF bytes.
 */
static void
escapeOf(int c, int shortForm, char *out) {
    const char *two = NULL;

    if (shortForm) {
        switch (c) {
            case 0x08: two = "\\b"; break;
            case 0x09: two = "\\t"; break;
            case 0x0A: two = "\\n"; break;
            case 0x0C: two = "\\f"; break;
            case 0x0D: two = "\\r"; break;
            case '\\': two = "\\\\"; break;
            default: break;
        }
    }
    if (two != NULL)
        snprintf(out, XP3_JSON_ESCAPE_BUF, "%s", two);
    else
        snprintf(out, XP3_JSON_ESCAPE_BUF, "\\u%04X", (unsigned int) c);
}

/*
 * Append what replaces a code point that is not an XML character, with
 * escape false: the result of the fallback function, called with the
 * six-character escape (D95), or U+FFFD without one. The function was
 * checked for its arity when the option was read; its own parameter
 * type is converted by the call, and its result to one xs:string here
 * (XPath 3.1, 3.1.5.3). Returns 0 or -1.
 */
static int
appendReplacement(xp3JsonParser *p, int c) {
    char escape[XP3_JSON_ESCAPE_BUF];
    xp3Value *args[1];
    xp3Value *result;
    const xmlChar *str;
    int ret;

    if (p->options->fallback == NULL)
        return(append(p, BAD_CAST "\xEF\xBF\xBD", 3));
    escapeOf(c, 0, escape);
    args[0] = xp3FuncAtomic(p->call,
                            xp3AtomicNewString(XP3_TYPE_STRING,
                                               BAD_CAST escape,
                                               strlen(escape)));
    if (args[0] == NULL)
        return(-1);
    result = xp3FuncCallItem(p->call, p->options->fallback, args, 1);
    if (result == NULL)
        return(-1);
    result = xp3FuncConvertResult(p->call, p->options->fallback, result,
                                  &xp3JsonStringType);
    if (result == NULL)
        return(-1);
    str = xp3FuncString(result);
    ret = append(p, str, strlen((const char *) str));
    xp3ValueUnref(result);
    return(ret);
}

/*
 * Append a character of a string, read raw or from an escape, as the
 * options say: with escape, a special character as its escape and any
 * other as itself; without, a character XML allows as itself and any
 * other as appendReplacement() says. c may be a lone surrogate.
 * Returns 0 or -1.
 */
static int
appendChar(xp3JsonParser *p, int c) {
    xmlChar bytes[4];
    char escape[XP3_JSON_ESCAPE_BUF];
    int len;

    if (p->options->escape && isSpecial(c)) {
        escapeOf(c, 1, escape);
        return(append(p, BAD_CAST escape, strlen(escape)));
    }
    if (!p->options->escape && !xp3IsXmlChar(c))
        return(appendReplacement(p, c));
    len = xp3EncodeChar(c, bytes);
    return(append(p, bytes, (size_t) len));
}

/* The value of a hexadecimal digit, or -1 */
static int
hexValue(int c) {
    if (isDigit(c))
        return(c - '0');
    if ((c >= 'a') && (c <= 'f'))
        return(c - 'a' + 10);
    if ((c >= 'A') && (c <= 'F'))
        return(c - 'A' + 10);
    return(-1);
}

/* Read the four hexadecimal digits at pos, in either case, without
 * moving. Returns their value, or -1 if there aren't four. */
static int
hexUnit(const xp3JsonParser *p, size_t pos) {
    int value = 0;
    int i;

    if (p->len - pos < 4)
        return(-1);
    for (i = 0; i < 4; i++) {
        int digit = hexValue(p->text[pos + (size_t) i]);

        if (digit < 0)
            return(-1);
        value = value * 16 + digit;
    }
    return(value);
}

/*
 * Read a \u escape after the u: four hexadecimal digits, and a second
 * escape after a high surrogate if it holds the low surrogate of the
 * pair, which together are one character. Any other surrogate is
 * unpaired and appended on its own. Returns 0 or -1.
 */
static int
readUnicodeEscape(xp3JsonParser *p) {
    int unit = hexUnit(p, p->pos);
    int low;

    if (unit < 0) {
        syntaxError(p, "four hexadecimal digits expected after \\u");
        return(-1);
    }
    p->pos += 4;
    if ((unit < 0xD800) || (unit > 0xDBFF))
        return(appendChar(p, unit));
    if ((p->len - p->pos < 6) || (p->text[p->pos] != '\\') ||
        (p->text[p->pos + 1] != 'u'))
        return(appendChar(p, unit));
    low = hexUnit(p, p->pos + 2);
    if ((low < 0xDC00) || (low > 0xDFFF))
        return(appendChar(p, unit));
    p->pos += 6;
    return(appendChar(p, 0x10000 + ((unit - 0xD800) << 10) +
                         (low - 0xDC00)));
}

/*
 * Whether the text at the current position holds a character XML 1.0
 * doesn't allow, in valid UTF-8.
 */
static int
nonXmlAt(const xp3JsonParser *p) {
    size_t left = p->len - p->pos;
    int len = (left > 4) ? 4 : (int) left;
    int c;

    if (left == 0)
        return(0);
    c = xp3GetUTF8Char(p->text + p->pos, &len);
    return((c >= 0) && !xp3IsXmlChar(c));
}

/*
 * Read an escape after its backslash. With liberal, a backslash before
 * a character that starts no escape is dropped and the character read
 * as it is (D95): "\x41" is "x41". A control character or another
 * character XML doesn't allow after the backslash is an error, also
 * with liberal: in a resource of fn:json-doc it stands for its own
 * escape, and a backslash can't start an escape before another one.
 * Returns 0 or -1.
 */
static int
readEscape(xp3JsonParser *p) {
    int c = peek(p);

    switch (c) {
        case '"':
        case '\\':
        case '/':
            p->pos++;
            return(appendChar(p, c));
        case 'b':
            p->pos++;
            return(appendChar(p, 0x08));
        case 'f':
            p->pos++;
            return(appendChar(p, 0x0C));
        case 'n':
            p->pos++;
            return(appendChar(p, 0x0A));
        case 'r':
            p->pos++;
            return(appendChar(p, 0x0D));
        case 't':
            p->pos++;
            return(appendChar(p, 0x09));
        case 'u':
            p->pos++;
            return(readUnicodeEscape(p));
        default:
            break;
    }
    if (p->options->liberal && (c >= 0x20) && !nonXmlAt(p))
        return(0);
    syntaxError(p, "an escape sequence expected after the backslash");
    return(-1);
}

/*
 * Read a character at or above U+007F: as it is, unless the options
 * change it (appendChar()). A byte that doesn't start valid UTF-8,
 * which a string from the application may hold, is kept as it is, as
 * the other string functions keep it. Returns 0 or -1.
 */
static int
readOtherChar(xp3JsonParser *p) {
    size_t left = p->len - p->pos;
    int len = (left > 4) ? 4 : (int) left;
    int c = xp3GetUTF8Char(p->text + p->pos, &len);
    size_t start = p->pos;

    if (c < 0) {
        p->pos++;
        return(append(p, p->text + start, 1));
    }
    p->pos += (size_t) len;
    if ((p->options->escape && isSpecial(c)) || !xp3IsXmlChar(c))
        return(appendChar(p, c));
    return(append(p, p->text + start, (size_t) len));
}

/* Whether a byte of a string is appended as it is, in a run */
static int
isPlainByte(xmlChar c) {
    return((c >= 0x20) && (c < 0x7F) && (c != '"') && (c != '\\'));
}

/*
 * Read a string after its opening quote, as the options say, into a
 * new xs:string. A control character U+0000 to U+001F must be escaped
 * (RFC 7159, 7), also with liberal (D95). With rawNonXml, one that XML
 * doesn't allow is read as if it were its escape (F&O 3.1, 17.5.2);
 * tab, LF and CR stay errors. Returns 0 or -1.
 */
static int
readString(xp3JsonParser *p, xp3Atomic **result) {
    *result = NULL;
    p->str.len = 0;
    p->str.counted = 0;
    for (;;) {
        size_t start = p->pos;
        int c;

        while ((p->pos < p->len) && isPlainByte(p->text[p->pos]))
            p->pos++;
        if ((p->pos > start) &&
            (append(p, p->text + start, p->pos - start) < 0))
            return(-1);

        c = peek(p);
        if (c == '"') {
            p->pos++;
            break;
        }
        if (c < 0) {
            syntaxError(p, "'\"' expected at the end of a string");
            return(-1);
        }
        if ((c < 0x20) && p->options->rawNonXml && !xp3IsXmlChar(c)) {
            p->pos++;
            if (appendChar(p, c) < 0)
                return(-1);
            continue;
        }
        if (c < 0x20) {
            syntaxError(p, "a control character in a string must be "
                        "escaped");
            return(-1);
        }
        if (c == '\\') {
            p->pos++;
            if (readEscape(p) < 0)
                return(-1);
        } else if (readOtherChar(p) < 0) {
            return(-1);
        }
    }
    *result = xp3AtomicNewString(XP3_TYPE_STRING, p->str.data, p->str.len);
    if (*result == NULL) {
        xp3FuncError(p->call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    return(0);
}

/*
 * With liberal, a key without quotes: an NCName other than true, false
 * and null (D95), whose characters are never special. Returns 0 or -1.
 */
static int
readName(xp3JsonParser *p, xp3Atomic **result) {
    size_t start = p->pos;
    size_t len;

    *result = NULL;
    while (p->pos < p->len) {
        size_t left = p->len - p->pos;
        int bytes = (left > 4) ? 4 : (int) left;
        int c = xp3GetUTF8Char(p->text + p->pos, &bytes);
        int ok;

        if (p->pos == start)
            ok = xp3IsNameStartChar(c);
        else
            ok = xp3IsNameChar(c);
        if ((c < 0) || !ok)
            break;
        p->pos += (size_t) bytes;
    }
    len = p->pos - start;
    if ((len == 0) ||
        ((len == 4) && (memcmp(p->text + start, "true", 4) == 0)) ||
        ((len == 5) && (memcmp(p->text + start, "false", 5) == 0)) ||
        ((len == 4) && (memcmp(p->text + start, "null", 4) == 0))) {
        p->pos = start;
        syntaxError(p, "a string expected as the key");
        return(-1);
    }
    *result = xp3AtomicNewString(XP3_TYPE_STRING, p->text + start, len);
    if (*result == NULL) {
        xp3FuncError(p->call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    return(0);
}

/*
 * Elements of fn:json-to-xml
 */

/*
 * Create the element of a value (F&O 3.1, 17.4.2) and append it to the
 * element of the innermost object or array, or to the document as the
 * outermost element, which declares the fn namespace as the default.
 * Sets p->node to it. Returns 0, or -1 after recording NO_MEMORY.
 */
static int
newElement(xp3JsonParser *p, const char *name) {
    xmlNodePtr parent = (xmlNodePtr) p->doc;
    xmlNodePtr element;

    if (p->depth > 0)
        parent = p->frames[p->depth - 1].element;
    element = xp3TreeAddElement(p->doc, parent, p->ns, name);
    if (element == NULL)
        goto error;
    if (p->ns == NULL) {
        p->ns = xp3TreeDeclareFnNs(element);
        if (p->ns == NULL)
            goto error;
    }
    p->node = element;
    return(0);

error:
    xp3FuncError(p->call, XP3_ERR_NO_MEMORY, NULL);
    return(-1);
}

/* Add text to the element of the value read last, unless it is empty.
 * Returns 0, or -1 after recording NO_MEMORY. */
static int
addText(xp3JsonParser *p, const xmlChar *text, size_t len) {
    if (xp3TreeAddText(p->doc, p->node, text, len) < 0) {
        xp3FuncError(p->call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    return(0);
}

/* Add an attribute in no namespace to an element. Returns 0, or -1
 * after recording NO_MEMORY. */
static int
addAttribute(xp3JsonParser *p, xmlNodePtr element, const char *name,
             const xmlChar *value) {
    if (xp3TreeSetAttribute(element, name, value) < 0) {
        xp3FuncError(p->call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    return(0);
}

/*
 * The escaped attribute of a string, or escaped-key of a key: true
 * when the escape option kept an escape in it, that is, when it holds
 * a backslash; never false (17.4.2). Returns 0 or -1.
 */
static int
markEscaped(xp3JsonParser *p, xmlNodePtr element, const char *name,
            const xmlChar *str) {
    if (!p->options->escape || (xmlStrchr(str, '\\') == NULL))
        return(0);
    return(addAttribute(p, element, name, BAD_CAST "true"));
}

/* Make the number element of a number, with its text as it is in the
 * JSON text (17.4.2). Returns XP3_JSON_VALUE or XP3_JSON_ERROR. */
static int
numberElement(xp3JsonParser *p, size_t start) {
    if (newElement(p, "number") < 0)
        return(XP3_JSON_ERROR);
    if (addText(p, p->text + start, p->pos - start) < 0)
        return(XP3_JSON_ERROR);
    return(XP3_JSON_VALUE);
}

/* Make the element of true, false or null. Returns XP3_JSON_VALUE or
 * XP3_JSON_ERROR. */
static int
literalElement(xp3JsonParser *p, const char *word) {
    const char *name = "boolean";

    if (word[0] == 'n')
        name = "null";
    if (newElement(p, name) < 0)
        return(XP3_JSON_ERROR);
    if ((word[0] != 'n') &&
        (addText(p, BAD_CAST word, strlen(word)) < 0))
        return(XP3_JSON_ERROR);
    return(XP3_JSON_VALUE);
}

/* Make the string element of a string. Returns XP3_JSON_VALUE or
 * XP3_JSON_ERROR. */
static int
stringElement(xp3JsonParser *p, const xp3Atomic *str) {
    const xmlChar *text = str->u.str;

    if (newElement(p, "string") < 0)
        return(XP3_JSON_ERROR);
    if (addText(p, text, strlen((const char *) text)) < 0)
        return(XP3_JSON_ERROR);
    if (markEscaped(p, p->node, "escaped", text) < 0)
        return(XP3_JSON_ERROR);
    return(XP3_JSON_VALUE);
}

/*
 * Values
 */

/*
 * Read a number. Without liberal, it must match the grammar of RFC
 * 7159, 6: an optional minus, an integer part without leading zeros, an
 * optional fraction and an optional exponent, each with digits. With
 * liberal, any lexical form of xs:double but INF and NaN is accepted
 * (D95): a plus sign, leading zeros, ".5" and "1.". The number is then
 * converted as the cast from xs:string converts it. Returns
 * XP3_JSON_VALUE or XP3_JSON_ERROR.
 */
static int
readNumber(xp3JsonParser *p, xp3Value **value) {
    char buf[XP3_JSON_NUMBER_BUF];
    char *copy = buf;
    size_t start = p->pos;
    size_t intStart;
    size_t intDigits;
    size_t fracDigits = 0;
    size_t len;
    int hasPoint = 0;
    double number;
    int ret;

    if ((peek(p) == '-') || (peek(p) == '+'))
        p->pos++;
    intStart = p->pos;
    intDigits = skipDigits(p);
    if (peek(p) == '.') {
        hasPoint = 1;
        p->pos++;
        fracDigits = skipDigits(p);
    }
    if (!p->options->liberal) {
        if (intDigits == 0) {
            syntaxError(p, "a digit expected");
            return(XP3_JSON_ERROR);
        }
        if ((intDigits > 1) && (p->text[intStart] == '0')) {
            p->pos = intStart;
            syntaxError(p, "a number can't start with 0 followed by "
                        "digits");
            return(XP3_JSON_ERROR);
        }
        if (hasPoint && (fracDigits == 0)) {
            syntaxError(p, "a digit expected after the decimal point");
            return(XP3_JSON_ERROR);
        }
    } else if (intDigits + fracDigits == 0) {
        syntaxError(p, "a digit expected");
        return(XP3_JSON_ERROR);
    }
    if ((peek(p) == 'e') || (peek(p) == 'E')) {
        p->pos++;
        if ((peek(p) == '-') || (peek(p) == '+'))
            p->pos++;
        if (skipDigits(p) == 0) {
            syntaxError(p, "a digit expected in the exponent");
            return(XP3_JSON_ERROR);
        }
    }

    if (p->doc != NULL)
        return(numberElement(p, start));
    len = p->pos - start;
    if (len >= sizeof(buf)) {
        copy = xmlMalloc(len + 1);
        if (copy == NULL) {
            xp3FuncError(p->call, XP3_ERR_NO_MEMORY, NULL);
            return(XP3_JSON_ERROR);
        }
    }
    memcpy(copy, p->text + start, len);
    copy[len] = 0;
    ret = xp3DoubleParse(copy, &number);
    if (copy != buf)
        xmlFree(copy);
    if (ret < 0) {
        xp3FuncError(p->call, XP3_ERR_NO_MEMORY, NULL);
        return(XP3_JSON_ERROR);
    }
    *value = xp3FuncAtomic(p->call, xp3AtomicNewDouble(number));
    if (*value == NULL)
        return(XP3_JSON_ERROR);
    return(XP3_JSON_VALUE);
}

/* Read true, false or null. Returns XP3_JSON_VALUE or
 * XP3_JSON_ERROR. */
static int
readLiteral(xp3JsonParser *p, const char *word, xp3Value **value) {
    size_t len = strlen(word);

    if ((p->len - p->pos < len) ||
        (memcmp(p->text + p->pos, word, len) != 0)) {
        syntaxError(p, "a value expected");
        return(XP3_JSON_ERROR);
    }
    p->pos += len;
    if (p->doc != NULL)
        return(literalElement(p, word));
    if (word[0] == 'n') {
        *value = xp3ValueEmpty();
        return(XP3_JSON_VALUE);
    }
    *value = xp3FuncAtomic(p->call, xp3AtomicNewBoolean(word[0] == 't'));
    if (*value == NULL)
        return(XP3_JSON_ERROR);
    return(XP3_JSON_VALUE);
}

/* Read a string value after its opening quote. Returns XP3_JSON_VALUE
 * or XP3_JSON_ERROR. */
static int
readStringValue(xp3JsonParser *p, xp3Value **value) {
    xp3Atomic *str;
    int ret;

    if (readString(p, &str) < 0)
        return(XP3_JSON_ERROR);
    if (p->doc != NULL) {
        ret = stringElement(p, str);
        xp3AtomicUnref(str);
        return(ret);
    }
    *value = xp3FuncAtomic(p->call, str);
    if (*value == NULL)
        return(XP3_JSON_ERROR);
    return(XP3_JSON_VALUE);
}

/*
 * Frames
 */

/* Open an object or array: a frame, and a level of the evaluation's
 * depth (D97). For XML, its element is the one read last. Returns 0,
 * or -1 after recording LIMIT or NO_MEMORY. */
static int
pushFrame(xp3JsonParser *p, int isObject) {
    xp3JsonFrame *frame;

    if (xp3FuncEnter(p->call) < 0)
        return(-1);
    if (p->depth == p->cap) {
        size_t cap = 16;
        xp3JsonFrame *frames;

        if (p->cap > 0)
            cap = p->cap * 2;
        frames = NULL;
        if (cap <= SIZE_MAX / sizeof(*frames))
            frames = xmlRealloc(p->frames, cap * sizeof(*frames));
        if (frames == NULL) {
            xp3FuncLeave(p->call);
            xp3FuncError(p->call, XP3_ERR_NO_MEMORY, NULL);
            return(-1);
        }
        p->frames = frames;
        p->cap = cap;
    }
    frame = &p->frames[p->depth];
    p->depth++;
    frame->isObject = isObject;
    frame->key = NULL;
    frame->element = p->node;
    xp3FuncMapBuilderInit(p->call, &frame->map);
    xp3FuncArrayBuilderInit(p->call, &frame->array);
    return(0);
}

/* Close the innermost frame, which makes its map or array the value
 * in *value; for XML, its element becomes the element read last.
 * Returns XP3_JSON_VALUE, or XP3_JSON_ERROR after recording
 * NO_MEMORY. */
static int
popFrame(xp3JsonParser *p, xp3Value **value) {
    xp3JsonFrame *frame;
    xp3Map *map;

    p->depth--;
    frame = &p->frames[p->depth];
    xp3FuncLeave(p->call);
    if (p->doc != NULL) {
        xp3MapBuilderClear(&frame->map);
        p->node = frame->element;
        return(XP3_JSON_VALUE);
    }
    if (!frame->isObject) {
        *value = xp3FuncArrayFinish(p->call, &frame->array);
        if (*value == NULL)
            return(XP3_JSON_ERROR);
        return(XP3_JSON_VALUE);
    }
    map = xp3MapBuilderFinish(&frame->map);
    if (map == NULL) {
        xp3FuncError(p->call, XP3_ERR_NO_MEMORY, NULL);
        return(XP3_JSON_ERROR);
    }
    *value = xp3ValueSingle(xp3ItemFromMap(map));
    if (*value == NULL) {
        xp3FuncError(p->call, XP3_ERR_NO_MEMORY, NULL);
        return(XP3_JSON_ERROR);
    }
    return(XP3_JSON_VALUE);
}

/* Abandon the frames that are open, after an error */
static void
clearFrames(xp3JsonParser *p) {
    while (p->depth > 0) {
        xp3JsonFrame *frame;

        p->depth--;
        frame = &p->frames[p->depth];
        xp3MapBuilderClear(&frame->map);
        xp3ArrayBuilderClear(&frame->array);
        if (frame->key != NULL)
            xp3AtomicUnref(frame->key);
        xp3FuncLeave(p->call);
    }
}

/*
 * Put an entry into the map of an object, as the duplicates option
 * says: keys compare as they are in the map, after escapes are
 * expanded or kept and characters replaced (D95), by op:same-key,
 * which for strings is the codepoint comparison 17.5.1 asks for.
 * Takes over key and value. Sets *found to whether the map had the key
 * already. Returns 0 or -1.
 */
static int
putEntry(xp3JsonParser *p, xp3JsonFrame *frame, xp3Atomic *key,
         xp3Value *value, int *found) {
    xp3JsonDuplicates duplicates = p->options->duplicates;
    xp3MapPutMode mode = XP3_MAP_KEEP;
    xp3MapWork work = { 0, 0 };
    xp3Atomic *kept = NULL;
    xp3ErrCode err;
    int ret = 0;

    if (duplicates == XP3_JSON_USE_LAST)
        mode = XP3_MAP_REPLACE;
    if (duplicates == XP3_JSON_REJECT)
        kept = xp3AtomicRef(key);
    err = xp3MapBuilderPut(&frame->map, key, value, mode, found, &work);
    if (err != XP3_ERR_OK) {
        xp3FuncMapError(p->call, err);
        ret = -1;
    } else if (xp3FuncMapWork(p->call, &work) < 0) {
        ret = -1;
    } else if (*found && (kept != NULL)) {
        xp3FuncError(p->call, XP3_ERR_FOJS0003, "the key \"%.40s\" "
                     "appears twice in a JSON object",
                     (const char *) kept->u.str);
        ret = -1;
    }
    if (kept != NULL)
        xp3AtomicUnref(kept);
    return(ret);
}

/*
 * For XML, give the element of a member of an object its key, as the
 * duplicates option says: retain keeps every member, and otherwise the
 * map builder of the object holds the keys seen, with no values, so
 * that use-first drops the element of a key seen before and reject
 * raises FOJS0003. Takes over key. Returns 0 or -1.
 */
static int
keyElement(xp3JsonParser *p, xp3JsonFrame *frame, xp3Atomic *key) {
    xmlNodePtr element = p->node;
    int found = 0;
    int ret;

    if (p->options->duplicates != XP3_JSON_RETAIN) {
        if (putEntry(p, frame, xp3AtomicRef(key), xp3ValueEmpty(),
                     &found) < 0)
            goto error;
    }
    if (found) {
        xmlUnlinkNode(element);
        xmlFreeNode(element);
        xp3AtomicUnref(key);
        return(0);
    }
    if (addAttribute(p, element, "key", key->u.str) < 0)
        goto error;
    ret = markEscaped(p, element, "escaped-key", key->u.str);
    xp3AtomicUnref(key);
    return(ret);

error:
    xp3AtomicUnref(key);
    return(-1);
}

/* Add a complete value to the innermost object or array. Takes over
 * the value. Returns 0 or -1. */
static int
addValue(xp3JsonParser *p, xp3Value *value) {
    xp3JsonFrame *frame = &p->frames[p->depth - 1];
    xp3Atomic *key = NULL;
    int found;

    if (frame->isObject) {
        key = frame->key;
        frame->key = NULL;
    }
    if (p->doc != NULL) {
        if (key == NULL)
            return(0);
        return(keyElement(p, frame, key));
    }
    if (key == NULL)
        return(xp3FuncArrayAdd(p->call, &frame->array, value));
    return(putEntry(p, frame, key, value, &found));
}

/*
 * Read the key of an entry of the innermost object, and the colon
 * after it: a string, or with liberal a name (readName()). Returns
 * XP3_JSON_MEMBER or XP3_JSON_ERROR.
 */
static int
readKey(xp3JsonParser *p) {
    xp3JsonFrame *frame = &p->frames[p->depth - 1];
    int ret;

    if (peek(p) == '"') {
        p->pos++;
        ret = readString(p, &frame->key);
    } else if (p->options->liberal) {
        ret = readName(p, &frame->key);
    } else {
        syntaxError(p, "a string expected as the key");
        return(XP3_JSON_ERROR);
    }
    if (ret < 0)
        return(XP3_JSON_ERROR);
    skipSpace(p);
    if (peek(p) != ':') {
        syntaxError(p, "':' expected after the key");
        return(XP3_JSON_ERROR);
    }
    p->pos++;
    return(XP3_JSON_MEMBER);
}

/*
 * Read the start of a value after an opening brace or bracket: the
 * closing one of an empty object or array, or the first key of an
 * object. Returns as readValue() does.
 */
static int
readOpened(xp3JsonParser *p, int isObject, xp3Value **value) {
    int close = ']';
    const char *name = "array";

    if (isObject) {
        close = '}';
        name = "map";
    }
    if ((p->doc != NULL) && (newElement(p, name) < 0))
        return(XP3_JSON_ERROR);
    if (pushFrame(p, isObject) < 0)
        return(XP3_JSON_ERROR);
    skipSpace(p);
    if (peek(p) == close) {
        p->pos++;
        return(popFrame(p, value));
    }
    if (isObject)
        return(readKey(p));
    return(XP3_JSON_MEMBER);
}

/*
 * Read a value, or the start of one: a scalar or an empty object or
 * array is complete, a non-empty object or array is opened. Each value
 * counts a step (D97). Returns XP3_JSON_VALUE with the value in *value,
 * XP3_JSON_MEMBER, or XP3_JSON_ERROR.
 */
static int
readValue(xp3JsonParser *p, xp3Value **value) {
    int c;

    *value = NULL;
    if (xp3FuncSteps(p->call, 1) < 0)
        return(XP3_JSON_ERROR);
    skipSpace(p);
    c = peek(p);
    switch (c) {
        case '{':
            p->pos++;
            return(readOpened(p, 1, value));
        case '[':
            p->pos++;
            return(readOpened(p, 0, value));
        case '"':
            p->pos++;
            return(readStringValue(p, value));
        case 't':
            return(readLiteral(p, "true", value));
        case 'f':
            return(readLiteral(p, "false", value));
        case 'n':
            return(readLiteral(p, "null", value));
        default:
            break;
    }
    if ((c == '-') || isDigit(c) ||
        (p->options->liberal && ((c == '+') || (c == '.'))))
        return(readNumber(p, value));
    syntaxError(p, "a value expected");
    return(XP3_JSON_ERROR);
}

/*
 * After a member of the innermost object or array: a comma and the
 * next member, or its closing brace or bracket, which makes it a
 * complete value. With liberal, a comma may come before the closing
 * one (D95). Returns as readValue() does.
 */
static int
readNext(xp3JsonParser *p, xp3Value **value) {
    xp3JsonFrame *frame = &p->frames[p->depth - 1];
    const char *expected = "',' or ']' expected";
    int close = ']';
    int c;

    *value = NULL;
    if (frame->isObject) {
        close = '}';
        expected = "',' or '}' expected";
    }
    skipSpace(p);
    c = peek(p);
    if (c == ',') {
        p->pos++;
        skipSpace(p);
        if (!p->options->liberal || (peek(p) != close)) {
            if (frame->isObject)
                return(readKey(p));
            return(XP3_JSON_MEMBER);
        }
    } else if (c != close) {
        syntaxError(p, expected);
        return(XP3_JSON_ERROR);
    }
    p->pos++;
    return(popFrame(p, value));
}

/*
 * Parse the whole text with a parser the caller set up: one value,
 * after an optional byte order mark and with whitespace around it.
 * Reading it counts its bytes as steps, and each value a step. Sets
 * *result to the value, or to NULL for XML. Returns 0, or -1 after
 * recording an error.
 */
static int
parseText(xp3JsonParser *p, xp3Value **result) {
    xp3Value *value = NULL;
    int state;
    int added;
    int ret = -1;

    *result = NULL;
    if (xp3FuncBytes(p->call, p->len) < 0)
        return(-1);
    if ((p->len >= 3) && (memcmp(p->text, "\xEF\xBB\xBF", 3) == 0))
        p->pos = 3;

    state = readValue(p, &value);
    for (;;) {
        if (state == XP3_JSON_ERROR)
            goto done;
        if (state == XP3_JSON_MEMBER) {
            state = readValue(p, &value);
            continue;
        }
        if (p->depth == 0)
            break;
        added = addValue(p, value);
        value = NULL;
        if (added < 0)
            goto done;
        state = readNext(p, &value);
    }
    skipSpace(p);
    if (p->pos < p->len) {
        syntaxError(p, "the end of the text expected after the value");
        goto done;
    }
    *result = value;
    value = NULL;
    ret = 0;

done:
    xp3ValueUnref(value);
    clearFrames(p);
    return(ret);
}

/**
 * Parse a JSON text into an XDM value (F&O 3.1, 17.5.1): a map, an
 * array, an xs:string, an xs:double, an xs:boolean, or the empty
 * sequence for null. The text may start with a byte order mark, which
 * is skipped, and must hold exactly one value, with whitespace around
 * it. Reading it counts its bytes as steps, and each value a step.
 *
 * Errors: FOJS0001 with the line and column for text that doesn't
 * match the grammar, FOJS0003 for a key twice in an object with
 * duplicates reject, XPDY0130 past the depth, step or sequence limits,
 * and whatever the fallback function raises.
 *
 * @param call     the call of fn:parse-json or fn:json-doc
 * @param text     the text in UTF-8
 * @param len      its length in bytes
 * @param options  the options, converted and checked
 * @param name     the function, for messages, such as "fn:parse-json"
 * @returns the value, or NULL after recording an error
 */
xp3Value *
xp3JsonParse(xp3FuncCall *call, const xmlChar *text, size_t len,
             const xp3JsonOptions *options, const char *name) {
    xp3JsonParser p;
    xp3Value *result;

    memset(&p, 0, sizeof(p));
    p.call = call;
    p.options = options;
    p.text = text;
    p.len = len;
    xp3StrBufInit(&p.str, name);
    parseText(&p, &result);
    xmlFree(p.frames);
    xmlFree(p.str.data);
    return(result);
}

/**
 * Parse a JSON text into its XML representation (F&O 3.1, 17.4.2), as
 * fn:json-to-xml does (17.5.3): the element of the outermost value
 * becomes the only child of a document, and declares the fn namespace
 * as the default. Elements, text and the key, escaped and escaped-key
 * attributes are added as the text is read, and what is built when an
 * error stops the parse stays in the document, which the caller frees.
 * The text is read and checked as xp3JsonParse() reads it, with the
 * same errors.
 *
 * @param call     the call of fn:json-to-xml
 * @param text     the text in UTF-8
 * @param len      its length in bytes
 * @param options  the options, converted and checked
 * @param doc      the document, empty
 * @returns 0, or -1 after recording an error
 */
int
xp3JsonParseXml(xp3FuncCall *call, const xmlChar *text, size_t len,
                const xp3JsonOptions *options, xmlDocPtr doc) {
    xp3JsonParser p;
    xp3Value *result;
    int ret;

    memset(&p, 0, sizeof(p));
    p.call = call;
    p.options = options;
    p.text = text;
    p.len = len;
    p.doc = doc;
    xp3StrBufInit(&p.str, "fn:json-to-xml");
    ret = parseText(&p, &result);
    xmlFree(p.frames);
    xmlFree(p.str.data);
    return(ret);
}
