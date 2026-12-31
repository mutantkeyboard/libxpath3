/*
 * xp3fnformat.c: formatting integers, numbers, dates and times
 *
 * Implementations of fn:format-integer (F&O 3.1, 4.6.1), fn:format-number
 * (4.7), the date formatting functions fn:format-dateTime,
 * fn:format-date and fn:format-time (9.8), and fn:default-language
 * (15.8), the language they use by default, bound to their signatures
 * in xp3func.c,
 * https://www.w3.org/TR/2017/REC-xpath-functions-31-20170321/.
 *
 * The date pictures format every numeric component as fn:format-integer
 * formats a number (D41), so both share the code below:
 *
 * - decimal digit patterns, with a digit family from the Unicode
 *   tables, optional and mandatory digit signs and grouping
 *   separators, regular or not (xp3DigitPattern);
 * - the other numbering sequences: letters, Roman numerals, English
 *   words, and the enclosed digits of Unicode (xp3Numbering, D53 to
 *   D56). A number a sequence can't show is written as with the format
 *   token 1, as 4.6.1 requires.
 *
 * fn:format-number writes its integer and fraction parts, and the
 * exponent, with the same digit patterns, but reads its own pictures
 * with the characters of a decimal format (D58 to D61).
 *
 * Languages, calendars and places (D52): words, ordinals and names are
 * English for every language, and the date functions write the prefix
 * [Language: en] when another one was asked for. The calendar is
 * Gregorian, AD or ISO; another calendar of the list of 9.8.4.8, or one
 * in a namespace, is formatted as AD after the prefix [Calendar: AD].
 * The library has no timezone database, so the place changes nothing.
 *
 * Results are built in an xp3StrBuf, which counts the bytes made as
 * steps and keeps them below the string limit; widths in a picture
 * that would pass it raise LIMIT before anything is allocated.
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <libxml/xmlmemory.h>
#include <libxml/xmlstring.h>

#include "private/xp3chars.h"
#include "private/xp3context.h"
#include "private/xp3datetime.h"
#include "private/xp3decimal.h"
#include "private/xp3double.h"
#include "private/xp3error.h"
#include "private/xp3func.h"
#include "private/xp3ops.h"
#include "private/xp3types.h"
#include "private/xp3unicode.h"
#include "private/xp3value.h"

/* Numbers with more digits than this, 10^36 and above, are not written
 * in words but with the format token 1 (D53) */
#define XP3_WORDS_MAX_DIGITS 36

/* The largest number written in Roman numerals; thousands are a row
 * of M (D54) */
#define XP3_ROMAN_MAX 9999

/* Numbers with more digits than this, 10^18 and above, are not
 * written in letters (D56) */
#define XP3_LETTERS_MAX_DIGITS 18

/* Bytes gathered before they are appended to the result */
#define XP3_WRITER_BLOCK 256

/* A width in a picture above the string limit, kept as this so that it
 * fits in 64 bits */
#define XP3_WIDTH_CAP ((uint64_t) XP3_STRING_MAX + 1)

/* The F&O 3.1, 9.8.4.1 component specifiers, and those a date or a
 * time has */
#define XP3_COMPONENTS "YMDdFWwHhPmsfZzCE"
#define XP3_DATE_COMPONENTS "YMDdFWwCE"
#define XP3_TIME_COMPONENTS "HhPmsf"

/*
 * English
 */

static const char *const xp3Units[20] = {
    "zero", "one", "two", "three", "four", "five", "six", "seven",
    "eight", "nine", "ten", "eleven", "twelve", "thirteen", "fourteen",
    "fifteen", "sixteen", "seventeen", "eighteen", "nineteen"
};

static const char *const xp3OrdinalUnits[20] = {
    "zeroth", "first", "second", "third", "fourth", "fifth", "sixth",
    "seventh", "eighth", "ninth", "tenth", "eleventh", "twelfth",
    "thirteenth", "fourteenth", "fifteenth", "sixteenth", "seventeenth",
    "eighteenth", "nineteenth"
};

static const char *const xp3Tens[10] = {
    "", "", "twenty", "thirty", "forty", "fifty", "sixty", "seventy",
    "eighty", "ninety"
};

static const char *const xp3OrdinalTens[10] = {
    "", "", "twentieth", "thirtieth", "fortieth", "fiftieth", "sixtieth",
    "seventieth", "eightieth", "ninetieth"
};

/* The short scale, by group of three digits from the right */
static const char *const xp3Scales[XP3_WORDS_MAX_DIGITS / 3] = {
    "", "thousand", "million", "billion", "trillion", "quadrillion",
    "quintillion", "sextillion", "septillion", "octillion", "nonillion",
    "decillion"
};

static const char *const xp3RomanHundreds[10] = {
    "", "c", "cc", "ccc", "cd", "d", "dc", "dcc", "dccc", "cm"
};

static const char *const xp3RomanTens[10] = {
    "", "x", "xx", "xxx", "xl", "l", "lx", "lxx", "lxxx", "xc"
};

static const char *const xp3RomanUnits[10] = {
    "", "i", "ii", "iii", "iv", "v", "vi", "vii", "viii", "ix"
};

/* Indexed by month, from 1 */
static const char *const xp3MonthNames[13] = {
    "", "january", "february", "march", "april", "may", "june", "july",
    "august", "september", "october", "november", "december"
};

/* Indexed by the ISO day of the week, from 1 for Monday */
static const char *const xp3DayNames[8] = {
    "", "monday", "tuesday", "wednesday", "thursday", "friday",
    "saturday", "sunday"
};

/*
 * Conventional abbreviations of the days, longest first, for a name
 * longer than the maximum width (F&O 3.1, 9.8.4.3, D55). Months are
 * only cut: their first three or four letters are their abbreviations.
 */
static const char *const xp3MondayShort[] = { "mon", "mo", NULL };
static const char *const xp3TuesdayShort[] = { "tues", "tue", "tu", NULL };
static const char *const xp3WednesdayShort[] = {
    "weds", "wed", "we", NULL
};
static const char *const xp3ThursdayShort[] = {
    "thurs", "thur", "thu", "th", NULL
};
static const char *const xp3FridayShort[] = { "fri", "fr", NULL };
static const char *const xp3SaturdayShort[] = { "sat", "sa", NULL };
static const char *const xp3SundayShort[] = { "sun", "su", NULL };

static const char *const *const xp3DayShort[8] = {
    NULL, xp3MondayShort, xp3TuesdayShort, xp3WednesdayShort,
    xp3ThursdayShort, xp3FridayShort, xp3SaturdayShort, xp3SundayShort
};

/* The calendars of the list of F&O 3.1, 9.8.4.8 other than AD and ISO,
 * which are formatted as AD with the prefix [Calendar: AD] */
static const char *const xp3OtherCalendars[] = {
    "AH", "AME", "AM", "AP", "AS", "BE", "CB", "CE", "CL", "CS", "EE",
    "FE", "JE", "KE", "KY", "ME", "MS", "NS", "OS", "RS", "SE", "SH",
    "SS", "TE", "VE", "VS"
};

/* Default presentation modifiers (F&O 3.1, 9.8.4.1) */
static const int xp3TokenOne[] = { '1' };
static const int xp3TokenTwoDigits[] = { '0', '1' };
static const int xp3TokenName[] = { 'n' };
static const int xp3TokenTimezone[] = { '0', '1', ':', '0', '1' };

#define XP3_TOKEN(token) token, sizeof(token) / sizeof((token)[0])

/*
 * Characters
 */

static int
isXmlSpace(int c) {
    return((c == ' ') || (c == '\t') || (c == '\n') || (c == '\r'));
}

static int
upperAscii(int c) {
    if ((c >= 'a') && (c <= 'z'))
        return(c - 'a' + 'A');
    return(c);
}

static int
lowerAscii(int c) {
    if ((c >= 'A') && (c <= 'Z'))
        return(c - 'A' + 'a');
    return(c);
}

/* Whether a character is an ASCII letter of a list */
static int
isOneOf(int c, const char *list) {
    if ((c <= 0) || (c >= 0x80))
        return(0);
    return(strchr(list, c) != NULL);
}

/* A string as code points */
typedef struct {
    int *chars;
    size_t count;
} xp3Chars;

/*
 * Decode len bytes of a string into code points, without XML
 * whitespace if skipSpace is set. Returns 0, or -1 after recording
 * NO_MEMORY; out->chars is then NULL.
 */
static int
decodeChars(xp3FuncCall *call, const xmlChar *str, size_t len,
            int skipSpace, xp3Chars *out) {
    size_t pos = 0;

    out->count = 0;
    out->chars = NULL;
    if (len >= SIZE_MAX / sizeof(int)) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    out->chars = xmlMalloc((len + 1) * sizeof(int));
    if (out->chars == NULL) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(-1);
    }
    while (pos < len) {
        int c = xp3NextChar(str, len, &pos);

        if (skipSpace && isXmlSpace(c))
            continue;
        out->chars[out->count] = c;
        out->count++;
    }
    return(0);
}

/*
 * Writing the result
 */

/*
 * The result being written, through a small block, so that long runs
 * of digits or spaces aren't appended one character at a time. It
 * counts the characters written, which widths are measured in.
 */
typedef struct {
    xp3FuncCall *call;
    xp3StrBuf *buf;
    size_t chars;               /* characters written so far */
    size_t used;                /* bytes in block */
    xmlChar block[XP3_WRITER_BLOCK];
} xp3Writer;

static void
writerInit(xp3Writer *w, xp3FuncCall *call, xp3StrBuf *buf) {
    w->call = call;
    w->buf = buf;
    w->chars = 0;
    w->used = 0;
}

/* Append the block to the result. Returns 0 or -1. */
static int
writerFlush(xp3Writer *w) {
    if (w->used == 0)
        return(0);
    if (xp3StrBufAppend(w->call, w->buf, w->block, w->used) < 0)
        return(-1);
    w->used = 0;
    return(0);
}

/*
 * Check that bytes more fit in a string before writing them, so that a
 * width far beyond the limit fails before anything is allocated.
 * Returns 0, or -1 after recording LIMIT.
 */
static int
writerReserve(xp3Writer *w, uint64_t bytes) {
    uint64_t written = (uint64_t) w->buf->len + w->used;

    if (bytes > (uint64_t) XP3_STRING_MAX - written) {
        xp3FuncError(w->call, XP3_ERR_LIMIT, "the result of %s would be "
                     "longer than 2 GB", w->buf->name);
        return(-1);
    }
    return(0);
}

/* Write a code point. Returns 0 or -1. */
static int
writerChar(xp3Writer *w, int c) {
    if (w->used + 4 > XP3_WRITER_BLOCK) {
        if (writerFlush(w) < 0)
            return(-1);
    }
    w->used += (size_t) xp3EncodeChar(c, w->block + w->used);
    w->chars++;
    return(0);
}

/* Write len bytes of UTF-8 text. Returns 0 or -1. */
static int
writerText(xp3Writer *w, const xmlChar *text, size_t len) {
    size_t i;

    for (i = 0; i < len; i++) {
        /* Count every byte that doesn't continue a character */
        if ((text[i] & 0xC0) != 0x80)
            w->chars++;
    }
    if (writerFlush(w) < 0)
        return(-1);
    return(xp3StrBufAppend(w->call, w->buf, text, len));
}

static int
writerString(xp3Writer *w, const char *text) {
    return(writerText(w, BAD_CAST text, strlen(text)));
}

/* Write spaces until the characters written since start reach width.
 * Returns 0 or -1. */
static int
writeSpacesTo(xp3Writer *w, size_t start, uint64_t width) {
    uint64_t written = w->chars - start;
    uint64_t count;
    uint64_t i;

    if (written >= width)
        return(0);
    count = width - written;
    if (writerReserve(w, count) < 0)
        return(-1);
    for (i = 0; i < count; i++) {
        if (writerChar(w, ' ') < 0)
            return(-1);
    }
    return(0);
}

/* Letter cases of words, names and Roman numerals */
typedef enum {
    XP3_CASE_LOWER = 0,
    XP3_CASE_UPPER,
    XP3_CASE_TITLE,             /* the first letter in upper case */
    XP3_CASE_KEEP               /* as the text is */
} xp3LetterCase;

/* Write len bytes of ASCII text in a letter case. Returns 0 or -1. */
static int
writeCased(xp3Writer *w, const char *text, size_t len,
           xp3LetterCase letterCase) {
    size_t i;

    for (i = 0; i < len; i++) {
        int c = (unsigned char) text[i];

        if (letterCase == XP3_CASE_UPPER)
            c = upperAscii(c);
        else if ((letterCase == XP3_CASE_TITLE) && (i == 0))
            c = upperAscii(c);
        if (writerChar(w, c) < 0)
            return(-1);
    }
    return(0);
}

/*
 * Decimal digit patterns (F&O 3.1, 4.6.1)
 */

/* A grouping separator and its position: the number of digit signs
 * between it and the right end of the pattern */
typedef struct {
    size_t position;
    int ch;
} xp3Separator;

/* A decimal digit pattern */
typedef struct {
    int zero;                   /* the zero of the digit family */
    size_t mandatory;           /* mandatory-digit-signs */
    size_t optional;            /* optional-digit-signs, '#' */
    xp3Separator *separators;   /* in the order of the pattern, so with
                                 * falling positions; NULL if none */
    size_t separatorCount;
    size_t groupSize;           /* G if the grouping is regular, else 0 */
} xp3DigitPattern;

static void
patternClear(xp3DigitPattern *pattern) {
    xmlFree(pattern->separators);
    pattern->separators = NULL;
    pattern->separatorCount = 0;
}

/* The pattern of the format token 1, which needs no clearing */
static void
patternOne(xp3DigitPattern *pattern) {
    memset(pattern, 0, sizeof(*pattern));
    pattern->zero = '0';
    pattern->mandatory = 1;
}

static int
isDecimalDigit(int c) {
    int zero;

    return(xp3UnicodeDigitValue(c, &zero) >= 0);
}

/* A grouping-separator-sign: a character that is neither a letter nor
 * a number, other than the optional digit sign */
static int
isGroupingSign(int c) {
    if (c == '#')
        return(0);
    if (xp3UnicodeIsInGroup(c, 'N') || xp3UnicodeIsInGroup(c, 'L'))
        return(0);
    return(1);
}

static int
hasDecimalDigit(const int *chars, size_t count) {
    size_t i;

    for (i = 0; i < count; i++) {
        if (isDecimalDigit(chars[i]))
            return(1);
    }
    return(0);
}

/*
 * The grouping size G if the separators are regular: all the same
 * character, the position of each a multiple of G, and each multiple of
 * G below the number of digit signs a position. G can only be the
 * smallest position, that of the last separator, and as positions are
 * distinct, the last condition holds if there are as many separators
 * as such multiples. Returns 0 if they are not regular.
 */
static size_t
regularGroupSize(const xp3DigitPattern *pattern) {
    size_t count = pattern->separatorCount;
    size_t signs = pattern->mandatory + pattern->optional;
    size_t size;
    size_t i;

    if (count == 0)
        return(0);
    size = pattern->separators[count - 1].position;
    for (i = 0; i < count; i++) {
        if (pattern->separators[i].ch != pattern->separators[0].ch)
            return(0);
        if (pattern->separators[i].position % size != 0)
            return(0);
    }
    if (count != (signs - 1) / size)
        return(0);
    return(size);
}

/* Fill in the positions of the separators, after the first pass of
 * parseDigitPattern() counted them. Returns 0, or -1 if memory
 * allocation failed. */
static int
placeSeparators(const int *chars, size_t count, size_t separators,
                xp3DigitPattern *pattern) {
    size_t signs = pattern->mandatory + pattern->optional;
    size_t seen = 0;
    size_t next = 0;
    size_t i;

    if (separators > SIZE_MAX / sizeof(xp3Separator))
        return(-1);
    pattern->separators = xmlMalloc(separators * sizeof(xp3Separator));
    if (pattern->separators == NULL)
        return(-1);
    for (i = 0; i < count; i++) {
        int c = chars[i];

        if ((c == '#') || isDecimalDigit(c)) {
            seen++;
            continue;
        }
        pattern->separators[next].position = signs - seen;
        pattern->separators[next].ch = c;
        next++;
    }
    pattern->separatorCount = separators;
    pattern->groupSize = regularGroupSize(pattern);
    return(0);
}

/*
 * Read a decimal digit pattern: optional-digit-signs, then
 * mandatory-digit-signs of one digit family, with grouping separators
 * only between digit signs. Returns XP3_ERR_OK, invalid with *reason
 * set for a pattern that breaks a rule, or XP3_ERR_NO_MEMORY; the
 * pattern is cleared with patternClear() after XP3_ERR_OK.
 */
static xp3ErrCode
parseDigitPattern(const int *chars, size_t count, xp3ErrCode invalid,
                  xp3DigitPattern *pattern, const char **reason) {
    size_t separators = 0;
    int afterSeparator = 1;
    size_t i;

    memset(pattern, 0, sizeof(*pattern));
    pattern->zero = -1;
    for (i = 0; i < count; i++) {
        int c = chars[i];
        int zero;

        if (c == '#') {
            if (pattern->mandatory > 0) {
                *reason = "an optional digit sign follows a mandatory one";
                return(invalid);
            }
            pattern->optional++;
            afterSeparator = 0;
        } else if (xp3UnicodeDigitValue(c, &zero) >= 0) {
            if (pattern->zero < 0) {
                pattern->zero = zero;
            } else if (zero != pattern->zero) {
                *reason = "its digits are from different digit families";
                return(invalid);
            }
            pattern->mandatory++;
            afterSeparator = 0;
        } else if (isGroupingSign(c)) {
            if (afterSeparator) {
                *reason = "a grouping separator is at its start or next "
                          "to another";
                return(invalid);
            }
            separators++;
            afterSeparator = 1;
        } else {
            *reason = "it has a letter, or a number that is not a "
                      "decimal digit";
            return(invalid);
        }
    }
    if (pattern->mandatory == 0) {
        *reason = "it has no mandatory digit sign";
        return(invalid);
    }
    if (afterSeparator) {
        *reason = "it ends with a grouping separator";
        return(invalid);
    }
    if (separators == 0)
        return(XP3_ERR_OK);
    if (placeSeparators(chars, count, separators, pattern) < 0)
        return(XP3_ERR_NO_MEMORY);
    return(XP3_ERR_OK);
}

/*
 * The grouping separator at a position, or 0 for none: at every
 * multiple of the group size for regular grouping, extended beyond the
 * pattern, else only where the pattern has one
 */
static int
separatorAt(const xp3DigitPattern *pattern, size_t position) {
    size_t low = 0;
    size_t high = pattern->separatorCount;

    if (pattern->groupSize > 0) {
        if (position % pattern->groupSize == 0)
            return(pattern->separators[0].ch);
        return(0);
    }
    /* Binary search over the falling positions */
    while (low < high) {
        size_t mid = low + (high - low) / 2;
        size_t found = pattern->separators[mid].position;

        if (found == position)
            return(pattern->separators[mid].ch);
        if (found > position)
            low = mid + 1;
        else
            high = mid;
    }
    return(0);
}

/*
 * Write digits in a pattern's digit family with its grouping
 * separators between them: leading zeros, the ASCII digits, then
 * trailing zeros. Positions count the digits to the right of a gap, as
 * fn:format-integer does, or with fromLeft those to its left, as
 * fractional seconds do (F&O 3.1, 9.8.4.5). Returns 0 or -1.
 */
static int
writeDigits(xp3Writer *w, const xp3DigitPattern *pattern, size_t leading,
            const char *digits, size_t len, size_t trailing, int fromLeft) {
    xmlChar encoded[4];
    uint64_t total = (uint64_t) leading + len + trailing;
    uint64_t bytes = total * (uint64_t) xp3EncodeChar(pattern->zero,
                                                       encoded);
    size_t i;

    /* At most one separator, of up to 4 bytes, per digit */
    if (pattern->separatorCount > 0)
        bytes += total * 4;
    if (writerReserve(w, bytes) < 0)
        return(-1);
    for (i = 0; i < (size_t) total; i++) {
        int value = 0;
        size_t position;
        int separator;

        if ((i >= leading) && (i < leading + len))
            value = digits[i - leading] - '0';
        if (writerChar(w, pattern->zero + value) < 0)
            return(-1);
        if (i + 1 == (size_t) total)
            break;
        if (pattern->separatorCount == 0)
            continue;
        if (fromLeft)
            position = i + 1;
        else
            position = (size_t) total - 1 - i;
        separator = separatorAt(pattern, position);
        if ((separator != 0) && (writerChar(w, separator) < 0))
            return(-1);
    }
    return(0);
}

/* The English ordinal suffix of a number given by its digits */
static const char *
ordinalSuffix(const char *digits, size_t len) {
    int last = digits[len - 1] - '0';
    int tens = 0;

    if (len >= 2)
        tens = digits[len - 2] - '0';
    if (tens == 1)
        return("th");
    if (last == 1)
        return("st");
    if (last == 2)
        return("nd");
    if (last == 3)
        return("rd");
    return("th");
}

/*
 * Write a number in a decimal digit pattern: padded with zeros to the
 * mandatory digits, then grouped, then with the ordinal suffix if
 * ordinal is set (F&O 3.1, 4.6.1, S1 to S5). Returns 0 or -1.
 */
static int
writeDecimal(xp3Writer *w, const xp3DigitPattern *pattern,
             const char *digits, size_t len, int ordinal) {
    size_t leading = 0;

    if (pattern->mandatory > len)
        leading = pattern->mandatory - len;
    if (writeDigits(w, pattern, leading, digits, len, 0, 0) < 0)
        return(-1);
    if (ordinal)
        return(writerString(w, ordinalSuffix(digits, len)));
    return(0);
}

/*
 * Numbering sequences
 */

/* The format tokens of fn:format-integer and of the presentation
 * modifiers of the date functions */
typedef enum {
    XP3_NUMBERING_DECIMAL = 0,  /* a decimal digit pattern */
    XP3_NUMBERING_LATIN,        /* a and A: a, b, ..., z, aa, ab, ... */
    XP3_NUMBERING_GREEK,        /* α and Α, the same with the 24 letters
                                 * of the Greek alphabet */
    XP3_NUMBERING_ROMAN,        /* i and I */
    XP3_NUMBERING_WORDS,        /* w, W and Ww */
    XP3_NUMBERING_CIRCLED,      /* ①: ⓪ for 0, ① to ㊿ for 1 to 50 */
    XP3_NUMBERING_PARENTHESIZED, /* ⑴ to ⒇ for 1 to 20 */
    XP3_NUMBERING_FULL_STOP,    /* ⒈ to ⒛ for 1 to 20 */
    XP3_NUMBERING_OTHER         /* any other token: as the token 1 */
} xp3NumberingKind;

typedef struct {
    xp3NumberingKind kind;
    xp3LetterCase letterCase;   /* letters, Roman numerals and words */
    xp3DigitPattern digits;     /* XP3_NUMBERING_DECIMAL */
} xp3Numbering;

static void
numberingClear(xp3Numbering *numbering) {
    patternClear(&numbering->digits);
}

/*
 * Classify a format token (F&O 3.1, 4.6.1): one with a decimal digit
 * is a decimal digit pattern, which must be valid; a, A, i, I, w, W,
 * Ww and the first members of the other sequences select those; any
 * other token is XP3_NUMBERING_OTHER. Returns as parseDigitPattern().
 */
static xp3ErrCode
parseNumbering(const int *chars, size_t count, xp3ErrCode invalid,
               xp3Numbering *numbering, const char **reason) {
    memset(numbering, 0, sizeof(*numbering));
    numbering->kind = XP3_NUMBERING_OTHER;
    if (hasDecimalDigit(chars, count)) {
        numbering->kind = XP3_NUMBERING_DECIMAL;
        return(parseDigitPattern(chars, count, invalid, &numbering->digits,
                                 reason));
    }
    if ((count == 2) && (chars[0] == 'W') && (chars[1] == 'w')) {
        numbering->kind = XP3_NUMBERING_WORDS;
        numbering->letterCase = XP3_CASE_TITLE;
        return(XP3_ERR_OK);
    }
    if (count != 1)
        return(XP3_ERR_OK);
    switch (chars[0]) {
        case 'a':
            numbering->kind = XP3_NUMBERING_LATIN;
            break;
        case 'A':
            numbering->kind = XP3_NUMBERING_LATIN;
            numbering->letterCase = XP3_CASE_UPPER;
            break;
        case 0x03B1:
            numbering->kind = XP3_NUMBERING_GREEK;
            break;
        case 0x0391:
            numbering->kind = XP3_NUMBERING_GREEK;
            numbering->letterCase = XP3_CASE_UPPER;
            break;
        case 'i':
            numbering->kind = XP3_NUMBERING_ROMAN;
            break;
        case 'I':
            numbering->kind = XP3_NUMBERING_ROMAN;
            numbering->letterCase = XP3_CASE_UPPER;
            break;
        case 'w':
            numbering->kind = XP3_NUMBERING_WORDS;
            break;
        case 'W':
            numbering->kind = XP3_NUMBERING_WORDS;
            numbering->letterCase = XP3_CASE_UPPER;
            break;
        case 0x2460:
            numbering->kind = XP3_NUMBERING_CIRCLED;
            break;
        case 0x2474:
            numbering->kind = XP3_NUMBERING_PARENTHESIZED;
            break;
        case 0x2488:
            numbering->kind = XP3_NUMBERING_FULL_STOP;
            break;
        default:
            break;
    }
    return(XP3_ERR_OK);
}

/*
 * Write a number from 1 in letters: a to z, then aa to zz, and so on,
 * counting in bijective base size. The letters are size code points
 * from first, skipping the one at gap, as the Greek alphabet skips
 * U+03C2, the final sigma, and U+03A2, which is unassigned. Returns 0
 * or -1.
 */
static int
writeLetters(xp3Writer *w, uint64_t value, int first, int size, int gap) {
    int letters[32];
    size_t count = 0;

    while (value > 0) {
        value--;
        letters[count] = (int) (value % (uint64_t) size);
        count++;
        value /= (uint64_t) size;
    }
    while (count > 0) {
        int index = letters[count - 1];
        int c = first + index;

        if (index >= gap)
            c++;
        if (writerChar(w, c) < 0)
            return(-1);
        count--;
    }
    return(0);
}

/* Write a number from 1 to XP3_ROMAN_MAX in Roman numerals. Returns 0
 * or -1. */
static int
writeRoman(xp3Writer *w, uint64_t value, xp3LetterCase letterCase) {
    const char *parts[3];
    uint64_t thousands = value / 1000;
    uint64_t i;
    int k;

    for (i = 0; i < thousands; i++) {
        if (writeCased(w, "m", 1, letterCase) < 0)
            return(-1);
    }
    parts[0] = xp3RomanHundreds[value / 100 % 10];
    parts[1] = xp3RomanTens[value / 10 % 10];
    parts[2] = xp3RomanUnits[value % 10];
    for (k = 0; k < 3; k++) {
        if (writeCased(w, parts[k], strlen(parts[k]), letterCase) < 0)
            return(-1);
    }
    return(0);
}

/* The code point of a number in an enclosed numbering, or -1 if the
 * sequence doesn't have it */
static int
enclosedChar(xp3NumberingKind kind, uint64_t value) {
    if (kind == XP3_NUMBERING_CIRCLED) {
        if (value == 0)
            return(0x24EA);
        if (value <= 20)
            return(0x2460 + (int) value - 1);
        if (value <= 35)
            return(0x3251 + (int) value - 21);
        if (value <= 50)
            return(0x32B1 + (int) value - 36);
        return(-1);
    }
    if ((value < 1) || (value > 20))
        return(-1);
    if (kind == XP3_NUMBERING_PARENTHESIZED)
        return(0x2474 + (int) value - 1);
    return(0x2488 + (int) value - 1);
}

/*
 * Numbers in English words
 */

/* Write one word in a letter case; "and" stays in lower case in title
 * case. Returns 0 or -1. */
static int
writeWord(xp3Writer *w, const char *word, xp3LetterCase letterCase) {
    if ((letterCase == XP3_CASE_TITLE) && (strcmp(word, "and") == 0))
        letterCase = XP3_CASE_LOWER;
    return(writeCased(w, word, strlen(word), letterCase));
}

/* Write " and " between parts of a number. Returns 0 or -1. */
static int
writeAnd(xp3Writer *w, xp3LetterCase letterCase) {
    if (writerString(w, " ") < 0)
        return(-1);
    if (writeWord(w, "and", letterCase) < 0)
        return(-1);
    return(writerString(w, " "));
}

/*
 * Write 1 to 99 in words: "twenty one" as a cardinal, "twenty-first"
 * as an ordinal, as Saxon-HE writes them. Returns 0 or -1.
 */
static int
writeTensAndUnits(xp3Writer *w, int value, xp3LetterCase letterCase,
                  int ordinal) {
    int tens = value / 10;
    int units = value % 10;

    if (value < 20) {
        if (ordinal)
            return(writeWord(w, xp3OrdinalUnits[value], letterCase));
        return(writeWord(w, xp3Units[value], letterCase));
    }
    if (units == 0) {
        if (ordinal)
            return(writeWord(w, xp3OrdinalTens[tens], letterCase));
        return(writeWord(w, xp3Tens[tens], letterCase));
    }
    if (writeWord(w, xp3Tens[tens], letterCase) < 0)
        return(-1);
    if (ordinal) {
        if (writerString(w, "-") < 0)
            return(-1);
        return(writeWord(w, xp3OrdinalUnits[units], letterCase));
    }
    if (writerString(w, " ") < 0)
        return(-1);
    return(writeWord(w, xp3Units[units], letterCase));
}

/* Write 1 to 999 in words, with the last word an ordinal if ordinal is
 * set. Returns 0 or -1. */
static int
writeHundreds(xp3Writer *w, int value, xp3LetterCase letterCase,
              int ordinal) {
    int hundreds = value / 100;
    int rest = value % 100;

    if (hundreds > 0) {
        if (writeWord(w, xp3Units[hundreds], letterCase) < 0)
            return(-1);
        if (writerString(w, " ") < 0)
            return(-1);
        if (ordinal && (rest == 0))
            return(writeWord(w, "hundredth", letterCase));
        if (writeWord(w, "hundred", letterCase) < 0)
            return(-1);
        if (rest == 0)
            return(0);
        if (writeAnd(w, letterCase) < 0)
            return(-1);
    }
    return(writeTensAndUnits(w, rest, letterCase, ordinal));
}

/* The value of the group of three digits of a number, counted from 0
 * at the right */
static int
digitGroup(const char *digits, size_t len, size_t group) {
    size_t end = len - 3 * group;
    size_t start = 0;
    int value = 0;
    size_t i;

    if (end > 3)
        start = end - 3;
    for (i = start; i < end; i++)
        value = value * 10 + (digits[i] - '0');
    return(value);
}

/*
 * Write a number below 10^36 in English words with the short scale,
 * as Saxon-HE writes them (D53): "and" after "hundred", and before the
 * last group when it is below one hundred, as in "two thousand and
 * twenty six". An ordinal changes the last word: "one hundred and
 * first", "one millionth". Returns 0 or -1.
 */
static int
writeWords(xp3Writer *w, const char *digits, size_t len,
           xp3LetterCase letterCase, int ordinal) {
    size_t groups = (len + 2) / 3;
    size_t lowest = 0;
    int started = 0;
    size_t k;

    if ((len == 1) && (digits[0] == '0')) {
        if (ordinal)
            return(writeWord(w, "zeroth", letterCase));
        return(writeWord(w, "zero", letterCase));
    }
    while (digitGroup(digits, len, lowest) == 0)
        lowest++;
    for (k = groups; k > 0; k--) {
        size_t group = k - 1;
        int value = digitGroup(digits, len, group);
        int last = (group == lowest);
        char scale[32];

        if (value == 0)
            continue;
        if (started) {
            int ret;

            if ((group == 0) && (value < 100))
                ret = writeAnd(w, letterCase);
            else
                ret = writerString(w, " ");
            if (ret < 0)
                return(-1);
        }
        started = 1;
        if (group == 0)
            return(writeHundreds(w, value, letterCase, ordinal));
        if (writeHundreds(w, value, letterCase, 0) < 0)
            return(-1);
        if (writerString(w, " ") < 0)
            return(-1);
        if (ordinal && last)
            snprintf(scale, sizeof(scale), "%sth", xp3Scales[group]);
        else
            snprintf(scale, sizeof(scale), "%s", xp3Scales[group]);
        if (writeWord(w, scale, letterCase) < 0)
            return(-1);
    }
    return(0);
}

/* The value of a number given by its digits, if it has at most
 * XP3_LETTERS_MAX_DIGITS of them. Returns 1, or 0 if it has more. */
static int
smallValue(const char *digits, size_t len, uint64_t *value) {
    size_t i;

    *value = 0;
    if (len > XP3_LETTERS_MAX_DIGITS)
        return(0);
    for (i = 0; i < len; i++)
        *value = *value * 10 + (uint64_t) (digits[i] - '0');
    return(1);
}

/*
 * Write a number, given by its ASCII digits without leading zeros ("0"
 * for zero), in a numbering. A number the sequence doesn't have, and
 * every number in XP3_NUMBERING_OTHER, is written with the format token
 * 1 (F&O 3.1, 4.6.1). An ordinal applies to digits and words, and the
 * fallback keeps it. Returns 0 or -1.
 */
static int
writeNumber(xp3Writer *w, const xp3Numbering *numbering, const char *digits,
            size_t len, int ordinal) {
    xp3DigitPattern one;
    uint64_t value;
    int small = smallValue(digits, len, &value);
    int c;

    switch (numbering->kind) {
        case XP3_NUMBERING_DECIMAL:
            return(writeDecimal(w, &numbering->digits, digits, len,
                                ordinal));
        case XP3_NUMBERING_WORDS:
            if (len <= XP3_WORDS_MAX_DIGITS)
                return(writeWords(w, digits, len, numbering->letterCase,
                                  ordinal));
            break;
        case XP3_NUMBERING_ROMAN:
            if (small && (value >= 1) && (value <= XP3_ROMAN_MAX))
                return(writeRoman(w, value, numbering->letterCase));
            break;
        case XP3_NUMBERING_LATIN:
            if (!small || (value < 1))
                break;
            if (numbering->letterCase == XP3_CASE_UPPER)
                return(writeLetters(w, value, 'A', 26, 26));
            return(writeLetters(w, value, 'a', 26, 26));
        case XP3_NUMBERING_GREEK:
            if (!small || (value < 1))
                break;
            if (numbering->letterCase == XP3_CASE_UPPER)
                return(writeLetters(w, value, 0x0391, 24, 17));
            return(writeLetters(w, value, 0x03B1, 24, 17));
        case XP3_NUMBERING_CIRCLED:
        case XP3_NUMBERING_PARENTHESIZED:
        case XP3_NUMBERING_FULL_STOP:
            if (!small)
                break;
            c = enclosedChar(numbering->kind, value);
            if (c >= 0)
                return(writerChar(w, c));
            break;
        default:
            break;
    }
    patternOne(&one);
    return(writeDecimal(w, &one, digits, len, ordinal));
}

/*
 * fn:format-integer (F&O 3.1, 4.6.1)
 */

/*
 * Read the format modifier of fn:format-integer, which must match
 * ^([co](\(.+\))?)?[at]?$. The string in parentheses selects a variant
 * that English doesn't have, and a and t choose between sequences that
 * English tells apart by their tokens, so both are ignored. Returns 1
 * for ordinal numbering, 0 for cardinal, or -1 if it is invalid.
 */
static int
parseFormatModifier(const xmlChar *mod, size_t len) {
    size_t pos = 0;
    int ordinal = 0;

    if ((pos < len) && ((mod[pos] == 'c') || (mod[pos] == 'o'))) {
        ordinal = (mod[pos] == 'o');
        pos++;
        if ((pos < len) && (mod[pos] == '(')) {
            size_t close = len - 1;
            size_t i;

            /* The last ')', followed by nothing or by a or t, closes
             * the string, as the greedy .+ of the expression matches */
            if ((mod[close] != ')') && (close > pos) &&
                (mod[close - 1] == ')') &&
                ((mod[close] == 'a') || (mod[close] == 't')))
                close--;
            if ((mod[close] != ')') || (close < pos + 2))
                return(-1);
            /* "." matches anything but a newline or a carriage return */
            for (i = pos + 1; i < close; i++) {
                if ((mod[i] == '\n') || (mod[i] == '\r'))
                    return(-1);
            }
            pos = close + 1;
        }
    }
    if ((pos < len) && ((mod[pos] == 'a') || (mod[pos] == 't')))
        pos++;
    if (pos != len)
        return(-1);
    return(ordinal);
}

/* The zero-length string, the result for the empty sequence */
static xp3Value *
emptyString(xp3FuncCall *call) {
    return(xp3FuncAtomic(call, xp3AtomicNewString(XP3_TYPE_STRING,
                                                  BAD_CAST "", 0)));
}

/**
 * fn:format-integer (F&O 3.1, 4.6.1): an integer formatted by a
 * picture, a primary format token and an optional format modifier
 * after the last semicolon. Decimal digit patterns follow the rules of
 * 4.6.1 at any size; the other sequences and their ranges are those of
 * D53 to D56. Words and ordinals are English for every language (D52),
 * so the language argument changes nothing and is never an error.
 *
 * @param call   the call
 * @param args   the integer, xs:integer?, the picture, xs:string, and
 *               for #3 the language, xs:string?
 * @param count  2 or 3
 * @returns an xs:string, the zero-length one for the empty sequence,
 *          or NULL after recording FODF1310 for an invalid picture,
 *          LIMIT or NO_MEMORY
 */
xp3Value *
xp3FnFormatInteger(xp3FuncCall *call, xp3Value **args, int count) {
    const xmlChar *picture = xp3FuncString(args[1]);
    size_t pictureLen = strlen((const char *) picture);
    size_t primaryLen = pictureLen;
    const xmlChar *modifier = BAD_CAST "";
    size_t modifierLen = 0;
    const xp3Atomic *value;
    const char *reason = NULL;
    const char *digits;
    xp3Chars token;
    xp3Numbering numbering;
    xp3StrBuf buf;
    xp3Writer w;
    xmlChar *text = NULL;
    xp3Value *result = NULL;
    xp3ErrCode err;
    int ordinal;
    size_t i;

    (void) count;
    token.chars = NULL;
    memset(&numbering, 0, sizeof(numbering));
    xp3StrBufInit(&buf, "fn:format-integer");
    if (xp3FuncSteps(call, 1) < 0)
        return(NULL);
    if (xp3ValueCount(args[0]) == 0)
        return(emptyString(call));
    if (xp3FuncBytes(call, pictureLen) < 0)
        return(NULL);

    for (i = pictureLen; i > 0; i--) {
        if (picture[i - 1] == ';') {
            primaryLen = i - 1;
            modifier = picture + i;
            modifierLen = pictureLen - i;
            break;
        }
    }
    if (primaryLen == 0) {
        xp3FuncError(call, XP3_ERR_FODF1310, "the picture \"%.40s\" has no "
                     "primary format token", (const char *) picture);
        return(NULL);
    }
    ordinal = parseFormatModifier(modifier, modifierLen);
    if (ordinal < 0) {
        xp3FuncError(call, XP3_ERR_FODF1310, "invalid format modifier in "
                     "the picture \"%.40s\"", (const char *) picture);
        return(NULL);
    }
    if (decodeChars(call, picture, primaryLen, 0, &token) < 0)
        return(NULL);
    err = parseNumbering(token.chars, token.count, XP3_ERR_FODF1310,
                         &numbering, &reason);
    if (err == XP3_ERR_NO_MEMORY) {
        xp3FuncError(call, err, NULL);
        goto done;
    }
    if (err != XP3_ERR_OK) {
        xp3FuncError(call, err, "invalid decimal digit pattern in the "
                     "picture \"%.40s\": %s", (const char *) picture,
                     reason);
        goto done;
    }

    value = args[0]->u.single.u.atomic;
    text = xp3DecimalToString(value->u.dec);
    if (text == NULL) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        goto done;
    }
    writerInit(&w, call, &buf);
    digits = (const char *) text;
    if (digits[0] == '-') {
        /* The absolute value, after a minus sign */
        if (writerChar(&w, '-') < 0)
            goto done;
        digits++;
    }
    if (writeNumber(&w, &numbering, digits, strlen(digits), ordinal) < 0)
        goto done;
    if (writerFlush(&w) < 0)
        goto done;
    result = xp3StrBufFinish(call, &buf);

done:
    xmlFree(buf.data);
    xmlFree(text);
    xmlFree(token.chars);
    numberingClear(&numbering);
    return(result);
}

/*
 * The date formatting functions (F&O 3.1, 9.8)
 */

/* The calendars of the date formatting functions (D52) */
typedef enum {
    XP3_CALENDAR_AD = 0,        /* Gregorian, with the eras AD and BC */
    XP3_CALENDAR_ISO,           /* ISO 8601: the era is "-" or none */
    XP3_CALENDAR_OTHER          /* another one: AD, with a prefix */
} xp3Calendar;

/* What a picture is formatted from */
typedef struct {
    const xp3DateTime *dt;
    int hasDate;                /* the components of a date */
    int hasTime;                /* the components of a time */
    xp3Calendar calendar;
    const char *name;           /* the function, for messages */
} xp3DateInput;

/*
 * A variable marker, split into its parts (F&O 3.1, 9.8.4.1 and
 * 9.8.4.2). The presentation modifier points into the decoded marker,
 * which the formatting may change.
 */
typedef struct {
    int component;
    int *first;                 /* first presentation modifier, NULL if
                                 * none */
    size_t firstCount;
    int second;                 /* second presentation modifier, 0 if
                                 * none */
    int hasWidth;
    uint64_t minWidth;          /* 0 if none or '*' */
    uint64_t maxWidth;          /* 0 if none or '*' */
} xp3Marker;

/* Compare two unsigned decimal numbers given by their ASCII digits as
 * code points: -1, 0 or 1 */
static int
compareNumbers(const int *a, size_t aLen, const int *b, size_t bLen) {
    size_t i;

    while ((aLen > 1) && (a[0] == '0')) {
        a++;
        aLen--;
    }
    while ((bLen > 1) && (b[0] == '0')) {
        b++;
        bLen--;
    }
    if (aLen != bLen) {
        if (aLen < bLen)
            return(-1);
        return(1);
    }
    for (i = 0; i < aLen; i++) {
        if (a[i] != b[i]) {
            if (a[i] < b[i])
                return(-1);
            return(1);
        }
    }
    return(0);
}

/*
 * Read one side of a width modifier: '*' as 0, or a number of at
 * least 1, with numbers above the string limit kept as XP3_WIDTH_CAP.
 * Returns 0, or -1 if it is neither.
 */
static int
parseWidthNumber(const int *chars, size_t count, uint64_t *value) {
    size_t i;

    *value = 0;
    if ((count == 1) && (chars[0] == '*'))
        return(0);
    if (count == 0)
        return(-1);
    for (i = 0; i < count; i++) {
        if ((chars[i] < '0') || (chars[i] > '9'))
            return(-1);
        if (*value < XP3_WIDTH_CAP)
            *value = *value * 10 + (uint64_t) (chars[i] - '0');
        if (*value > XP3_WIDTH_CAP)
            *value = XP3_WIDTH_CAP;
    }
    if (*value == 0)
        return(-1);
    return(0);
}

/*
 * Read a width modifier after its comma: min-width, then optionally a
 * hyphen and max-width, each a number of at least 1 or '*', with the
 * minimum not above the maximum. Returns 0, or -1 if it is invalid.
 */
static int
parseWidth(const int *chars, size_t count, xp3Marker *marker) {
    size_t hyphen = count;
    size_t i;

    for (i = 0; i < count; i++) {
        if (chars[i] == '-') {
            hyphen = i;
            break;
        }
    }
    marker->hasWidth = 1;
    if (parseWidthNumber(chars, hyphen, &marker->minWidth) < 0)
        return(-1);
    if (hyphen == count)
        return(0);
    if (parseWidthNumber(chars + hyphen + 1, count - hyphen - 1,
                         &marker->maxWidth) < 0)
        return(-1);
    if ((marker->minWidth > 0) && (marker->maxWidth > 0) &&
        (compareNumbers(chars, hyphen, chars + hyphen + 1,
                        count - hyphen - 1) > 0))
        return(-1);
    return(0);
}

/*
 * Split a variable marker without its whitespace: the component
 * specifier, the presentation modifiers, and after the last comma the
 * width modifier. If what follows the specifier has more than one
 * character and ends with a, t, c or o, that is the second
 * presentation modifier. A semicolon in presentation modifiers that
 * aren't a decimal digit pattern is an error, as in Saxon: the ordinal
 * is [Dwo] here, and [Dw;o] is a mistake carried over from
 * fn:format-integer. In a digit pattern it is a grouping separator,
 * [Y9;999], as 9.8.4.2 allows and QT3 expects, and [D1;o] fails as a
 * pattern (D57). Returns 0, or -1 with *reason set if the marker is
 * invalid.
 */
static int
parseMarker(int *chars, size_t count, xp3Marker *marker,
            const char **reason) {
    size_t end = count;
    size_t modifiers;
    size_t i;

    memset(marker, 0, sizeof(*marker));
    if (count == 0) {
        *reason = "it is empty";
        return(-1);
    }
    if (!isOneOf(chars[0], XP3_COMPONENTS)) {
        *reason = "unknown component specifier";
        return(-1);
    }
    marker->component = chars[0];
    for (i = count; i > 1; i--) {
        if (chars[i - 1] == ',') {
            end = i - 1;
            break;
        }
    }
    modifiers = end - 1;
    if (!hasDecimalDigit(chars + 1, modifiers)) {
        for (i = 1; i < end; i++) {
            if (chars[i] == ';') {
                *reason = "a semicolon is in its presentation modifier; an "
                          "ordinal is written as [Dwo]";
                return(-1);
            }
        }
    }
    if (modifiers > 0) {
        int last = chars[end - 1];

        marker->first = chars + 1;
        marker->firstCount = modifiers;
        if ((modifiers > 1) && isOneOf(last, "atco")) {
            marker->second = last;
            marker->firstCount--;
        }
    }
    if ((end < count) && (parseWidth(chars + end + 1, count - end - 1,
                                     marker) < 0)) {
        *reason = "invalid width modifier";
        return(-1);
    }
    return(0);
}

/* The case of a name token N, n or Nn, or -1 for another token */
static int
nameCase(const int *token, size_t count) {
    if ((count == 1) && (token[0] == 'N'))
        return(XP3_CASE_UPPER);
    if ((count == 1) && (token[0] == 'n'))
        return(XP3_CASE_LOWER);
    if ((count == 2) && (token[0] == 'N') && (token[1] == 'n'))
        return(XP3_CASE_TITLE);
    return(-1);
}

/*
 * Write a name for a marker: cut to the maximum width, then padded
 * with spaces to the minimum (F&O 3.1, 9.8.4.3). A name that is too
 * long becomes the longest of its abbreviations that fits, if it has
 * any, or its first characters (D55). Names are ASCII. Returns 0 or -1.
 */
static int
writeName(xp3Writer *w, const xp3Marker *marker, const char *name,
          const char *const *abbreviations, xp3LetterCase letterCase) {
    size_t start = w->chars;
    size_t len = strlen(name);

    if ((marker->maxWidth > 0) && (len > marker->maxWidth)) {
        const char *shorter = NULL;
        size_t i;

        for (i = 0; (abbreviations != NULL) && (abbreviations[i] != NULL);
             i++) {
            if (strlen(abbreviations[i]) <= marker->maxWidth) {
                shorter = abbreviations[i];
                break;
            }
        }
        if (shorter != NULL) {
            name = shorter;
            len = strlen(shorter);
        } else {
            len = (size_t) marker->maxWidth;
        }
    }
    if (writeCased(w, name, len, letterCase) < 0)
        return(-1);
    return(writeSpacesTo(w, start, marker->minWidth));
}

/* How an integer-valued component is presented (F&O 3.1, 9.8.4.3) */
typedef struct {
    const int *defaultToken;
    size_t defaultCount;
    const char *const *names;   /* by value, NULL for a component
                                 * without names */
    const char *const *const *abbreviations; /* by value, or NULL */
    int isYear;
} xp3Component;

/* The year modulo 10 to the power N of F&O 3.1, 9.8.4.4 */
static uint64_t
truncateYear(uint64_t year, const xp3Marker *marker,
             const xp3Numbering *numbering) {
    uint64_t digits = 0;
    uint64_t power = 1;
    uint64_t i;

    if (marker->maxWidth > 0) {
        digits = marker->maxWidth;
    } else if ((marker->first != NULL) &&
               (numbering->kind == XP3_NUMBERING_DECIMAL)) {
        uint64_t signs = (uint64_t) numbering->digits.mandatory +
                         numbering->digits.optional;

        if (signs >= 2)
            digits = signs;
    }
    /* Years have at most ten digits */
    if ((digits == 0) || (digits >= 10))
        return(year);
    for (i = 0; i < digits; i++)
        power *= 10;
    return(year % power);
}

/* Record FOFD1340 for a marker */
static void
markerError(xp3FuncCall *call, const xp3DateInput *in, const xmlChar *text,
            size_t len, const char *reason) {
    int shown = 40;

    if (len < 40)
        shown = (int) len;
    xp3FuncError(call, XP3_ERR_FOFD1340, "invalid variable marker "
                 "[%.*s] in the picture of %s: %s", shown,
                 (const char *) text, in->name, reason);
}

/*
 * Write an integer-valued component: by name if the first presentation
 * modifier is N, n or Nn and the component has names, otherwise as
 * fn:format-integer writes a number, with the width rules of F&O 3.1,
 * 9.8.4.3 and the year rule of 9.8.4.4. An unsupported token is
 * replaced by the default. Returns 0 or -1.
 */
static int
writeComponent(xp3Writer *w, const xp3DateInput *in, const xp3Marker *marker,
               const xmlChar *text, size_t textLen, uint64_t value,
               const xp3Component *component) {
    const int *token = component->defaultToken;
    size_t tokenCount = component->defaultCount;
    const char *reason = NULL;
    xp3Numbering numbering;
    xp3ErrCode err;
    char digits[32];
    size_t start;
    int letterCase;
    int ret;

    memset(&numbering, 0, sizeof(numbering));
    if (marker->first != NULL) {
        token = marker->first;
        tokenCount = marker->firstCount;
    }
    letterCase = nameCase(token, tokenCount);
    if ((letterCase >= 0) && (component->names == NULL)) {
        token = component->defaultToken;
        tokenCount = component->defaultCount;
        letterCase = -1;
    }
    if (letterCase < 0) {
        err = parseNumbering(token, tokenCount, XP3_ERR_FOFD1340, &numbering,
                             &reason);
        if (err == XP3_ERR_NO_MEMORY) {
            xp3FuncError(w->call, err, NULL);
            return(-1);
        }
        if (err != XP3_ERR_OK) {
            markerError(w->call, in, text, textLen, reason);
            return(-1);
        }
        if (numbering.kind == XP3_NUMBERING_OTHER) {
            numberingClear(&numbering);
            token = component->defaultToken;
            tokenCount = component->defaultCount;
            letterCase = nameCase(token, tokenCount);
            if (letterCase < 0) {
                /* The defaults are valid and need no memory */
                parseNumbering(token, tokenCount, XP3_ERR_FOFD1340,
                               &numbering, &reason);
            }
        }
    }
    if (letterCase >= 0) {
        const char *const *abbreviations = NULL;

        if (component->abbreviations != NULL)
            abbreviations = component->abbreviations[value];
        return(writeName(w, marker, component->names[value], abbreviations,
                         (xp3LetterCase) letterCase));
    }

    if (component->isYear)
        value = truncateYear(value, marker, &numbering);
    if ((numbering.kind == XP3_NUMBERING_DECIMAL) && marker->hasWidth &&
        (numbering.digits.separatorCount == 0) &&
        (marker->minWidth > numbering.digits.mandatory))
        numbering.digits.mandatory = (size_t) marker->minWidth;
    snprintf(digits, sizeof(digits), "%llu", (unsigned long long) value);
    start = w->chars;
    ret = writeNumber(w, &numbering, digits, strlen(digits),
                      marker->second == 'o');
    numberingClear(&numbering);
    if (ret < 0)
        return(-1);
    return(writeSpacesTo(w, start, marker->minWidth));
}

/*
 * Write the fractional seconds (F&O 3.1, 9.8.4.5) of nanoseconds. The
 * digits are cut to the digit signs of the adjusted pattern, never
 * rounded, trailing zeros beyond the mandatory digits are dropped, and
 * the mandatory ones are filled with zeros. The pattern is read
 * backwards, as 9.8.4.5 reverses it, so its grouping separators count
 * from the left. The token 1 alone, or a width modifier without a
 * maximum, keeps every digit. Returns 0 or -1.
 */
static int
writeFraction(xp3Writer *w, const xp3DateInput *in, const xp3Marker *marker,
              const xmlChar *text, size_t textLen) {
    xp3DigitPattern pattern;
    const char *reason = NULL;
    char digits[16];
    size_t len = 9;
    uint64_t mandatory;
    uint64_t signs;
    uint64_t keep;
    int unlimited = 0;
    xp3ErrCode err;
    int ret;

    snprintf(digits, sizeof(digits), "%09ld", (long) in->dt->nanosecond);
    while ((len > 0) && (digits[len - 1] == '0'))
        len--;

    if ((marker->first != NULL) &&
        hasDecimalDigit(marker->first, marker->firstCount)) {
        size_t i;

        for (i = 0; i < marker->firstCount / 2; i++) {
            int c = marker->first[i];

            marker->first[i] = marker->first[marker->firstCount - 1 - i];
            marker->first[marker->firstCount - 1 - i] = c;
        }
        err = parseDigitPattern(marker->first, marker->firstCount,
                                XP3_ERR_FOFD1340, &pattern, &reason);
        if (err == XP3_ERR_NO_MEMORY) {
            xp3FuncError(w->call, err, NULL);
            return(-1);
        }
        if (err != XP3_ERR_OK) {
            markerError(w->call, in, text, textLen, reason);
            return(-1);
        }
    } else {
        /* The default 1, also for a token without a digit, whose
         * output 9.8.4.5 leaves to the implementation */
        patternOne(&pattern);
    }

    mandatory = pattern.mandatory;
    signs = mandatory + pattern.optional;
    if (!marker->hasWidth && (signs == 1) && (pattern.separatorCount == 0))
        unlimited = 1;
    if (marker->hasWidth) {
        if (marker->minWidth > mandatory)
            mandatory = marker->minWidth;
        if (signs < mandatory)
            signs = mandatory;
        if (marker->maxWidth == 0)
            unlimited = 1;
        else if (signs < marker->maxWidth)
            signs = marker->maxWidth;
    }
    keep = len;
    if (!unlimited && (keep > signs))
        keep = signs;
    while ((keep > mandatory) && (digits[keep - 1] == '0'))
        keep--;
    if (mandatory > keep)
        ret = writeDigits(w, &pattern, 0, digits, (size_t) keep,
                          (size_t) (mandatory - keep), 1);
    else
        ret = writeDigits(w, &pattern, 0, digits, (size_t) keep, 0, 1);
    patternClear(&pattern);
    return(ret);
}

/* Write a number of at least width digits in the digit family of a
 * zero, for timezones. Returns 0 or -1. */
static int
writePadded(xp3Writer *w, int zero, int value, size_t width) {
    xp3DigitPattern plain;
    char digits[16];
    size_t len;
    size_t leading = 0;

    patternOne(&plain);
    plain.zero = zero;
    snprintf(digits, sizeof(digits), "%d", value);
    len = strlen(digits);
    if (width > len)
        leading = width - len;
    return(writeDigits(w, &plain, leading, digits, len, 0, 0));
}

/* The military timezone letter of an offset in minutes, or 0 if it
 * has none: Z, A to M without J east, N to Y west */
static int
militaryLetter(int offset) {
    int hours = offset / 60;

    if ((offset % 60 != 0) || (hours < -12) || (hours > 12))
        return(0);
    if (hours == 0)
        return('Z');
    if (hours < 0)
        return('N' - hours - 1);
    if (hours < 10)
        return('A' + hours - 1);
    return('K' + hours - 10);
}

/*
 * Write an offset as a displacement from UTC (F&O 3.1, 9.8.4.6) in the
 * form a decimal digit pattern selects: with a grouping separator, hours
 * and minutes separated by it; one or two digits, the hours, and the
 * minutes after a colon if there are any; three or four digits, hours
 * and minutes without a separator. Returns 0 or -1.
 */
static int
writeOffset(xp3Writer *w, const xp3DigitPattern *pattern, int offset,
            int second) {
    int hours;
    int minutes;
    size_t width;

    if ((second == 't') && (offset == 0))
        return(writerChar(w, 'Z'));
    if (offset < 0) {
        if (writerChar(w, '-') < 0)
            return(-1);
        offset = -offset;
    } else if (writerChar(w, '+') < 0) {
        return(-1);
    }
    hours = offset / 60;
    minutes = offset % 60;
    if (pattern->separatorCount > 0) {
        size_t signs = pattern->mandatory + pattern->optional;
        size_t before = signs - pattern->separators[0].position;

        width = 1;
        if (before > pattern->optional + 1)
            width = before - pattern->optional;
        if (writePadded(w, pattern->zero, hours, width) < 0)
            return(-1);
        if (writerChar(w, pattern->separators[0].ch) < 0)
            return(-1);
        return(writePadded(w, pattern->zero, minutes, 2));
    }
    width = pattern->mandatory;
    if (width <= 2) {
        if (writePadded(w, pattern->zero, hours, width) < 0)
            return(-1);
        if (minutes == 0)
            return(0);
        if (writerChar(w, ':') < 0)
            return(-1);
        return(writePadded(w, pattern->zero, minutes, 2));
    }
    if (width > 4)
        width = 4;
    return(writePadded(w, pattern->zero, hours * 100 + minutes, width));
}

/*
 * Write a timezone, Z or z (F&O 3.1, 9.8.4.6): nothing without one but
 * J for military letters, a letter for an offset that has one, and
 * otherwise a numeric offset, after "GMT" for z. There are no timezone
 * names (D52), so N gives the offset as 01:01 does, and so does a token
 * that isn't numeric. Padded with spaces to the minimum width, never
 * cut. Returns 0 or -1.
 */
static int
writeTimezone(xp3Writer *w, const xp3DateInput *in, const xp3Marker *marker,
              const xmlChar *text, size_t textLen) {
    const int *token = xp3TokenTimezone;
    size_t tokenCount = sizeof(xp3TokenTimezone) / sizeof(int);
    const char *reason = NULL;
    xp3DigitPattern pattern;
    size_t start = w->chars;
    int military = 0;
    int letter = 0;
    int utcAsZ;
    xp3ErrCode err;
    int ret;

    if (marker->first != NULL) {
        military = (marker->firstCount == 1) && (marker->first[0] == 'Z');
        if (hasDecimalDigit(marker->first, marker->firstCount)) {
            token = marker->first;
            tokenCount = marker->firstCount;
        }
    }
    if (!in->dt->hasTimezone) {
        if (military)
            return(writerChar(w, 'J'));
        return(0);
    }
    if (military)
        letter = militaryLetter(in->dt->timezone);
    if (letter != 0) {
        if (writerChar(w, letter) < 0)
            return(-1);
        return(writeSpacesTo(w, start, marker->minWidth));
    }

    err = parseDigitPattern(token, tokenCount, XP3_ERR_FOFD1340, &pattern,
                            &reason);
    if (err == XP3_ERR_NO_MEMORY) {
        xp3FuncError(w->call, err, NULL);
        return(-1);
    }
    if (err != XP3_ERR_OK) {
        markerError(w->call, in, text, textLen, reason);
        return(-1);
    }
    /* "GMT" goes before an offset, and Z for UTC is none */
    utcAsZ = (marker->second == 't') && (in->dt->timezone == 0);
    ret = 0;
    if ((marker->component == 'z') && !utcAsZ)
        ret = writerString(w, "GMT");
    if (ret == 0)
        ret = writeOffset(w, &pattern, in->dt->timezone, marker->second);
    patternClear(&pattern);
    if (ret < 0)
        return(-1);
    return(writeSpacesTo(w, start, marker->minWidth));
}

/* The remainder of a floored division by a positive divisor */
static int64_t
floorMod(int64_t a, int64_t b) {
    int64_t r = a % b;

    if (r < 0)
        r += b;
    return(r);
}

/* The ISO day of the week of a day number, 1 for Monday to 7: day 0,
 * 0000-01-01, is a Saturday */
static int
isoWeekday(int64_t day) {
    return((int) floorMod(day + 5, 7) + 1);
}

/*
 * The week of the year (ISO 8601) and the week of the month (F&O 3.1,
 * 9.8.4.8) of a date: each Monday-to-Sunday week belongs to the year
 * and the month of its Thursday and is numbered from 1 there, so a
 * date can fall in a week of the year or month before or after its
 * own.
 */
static void
weekNumbers(const xp3DateTime *dt, int64_t *weekOfYear,
            int64_t *weekOfMonth) {
    int64_t day = xp3DayNumber(dt->year, dt->month, dt->day);
    int64_t thursday = day - isoWeekday(day) + 4;
    int64_t year;
    int month;
    int dayOfMonth;

    xp3DayToDate(thursday, &year, &month, &dayOfMonth);
    *weekOfYear = (thursday - xp3DayNumber(year, 1, 1)) / 7 + 1;
    *weekOfMonth = (dayOfMonth - 1) / 7 + 1;
}

/*
 * Write P, E or C (F&O 3.1, 9.8.4.7), whose output is
 * implementation-defined: a.m. and p.m. in the case of N, n or Nn,
 * lower case by default; the era, AD or BC, and "-" or nothing for the
 * ISO calendar; the calendar, Gregorian or ISO. Returns 0 or -1.
 */
static int
writeOther(xp3Writer *w, const xp3DateInput *in, const xp3Marker *marker) {
    const xp3DateTime *dt = in->dt;
    int letterCase = XP3_CASE_LOWER;
    const char *name;

    if (marker->component == 'P') {
        name = "a.m.";
        if (dt->hour >= 12)
            name = "p.m.";
        if (marker->first != NULL)
            letterCase = nameCase(marker->first, marker->firstCount);
        if (letterCase < 0)
            letterCase = XP3_CASE_LOWER;
        /* Every letter is the first of its abbreviation */
        if (letterCase == XP3_CASE_TITLE)
            letterCase = XP3_CASE_UPPER;
        return(writeName(w, marker, name, NULL,
                         (xp3LetterCase) letterCase));
    }
    if (marker->component == 'E') {
        if (in->calendar == XP3_CALENDAR_ISO) {
            name = "";
            if (dt->year < 0)
                name = "-";
        } else {
            /* Year 0 is 1 BC (doc/DESIGN.md 4.2) */
            name = "AD";
            if (dt->year <= 0)
                name = "BC";
        }
        return(writeName(w, marker, name, NULL, XP3_CASE_KEEP));
    }
    name = "Gregorian";
    if (in->calendar == XP3_CALENDAR_ISO)
        name = "ISO";
    return(writeName(w, marker, name, NULL, XP3_CASE_KEEP));
}

/* Write one marker of a known component that the value has. Returns 0
 * or -1. */
static int
writeMarkerValue(xp3Writer *w, const xp3DateInput *in,
                 const xp3Marker *marker, const xmlChar *text,
                 size_t textLen) {
    static const xp3Component plain = {
        XP3_TOKEN(xp3TokenOne), NULL, NULL, 0
    };
    static const xp3Component year = {
        XP3_TOKEN(xp3TokenOne), NULL, NULL, 1
    };
    static const xp3Component twoDigits = {
        XP3_TOKEN(xp3TokenTwoDigits), NULL, NULL, 0
    };
    static const xp3Component month = {
        XP3_TOKEN(xp3TokenOne), xp3MonthNames, NULL, 0
    };
    static const xp3Component weekday = {
        XP3_TOKEN(xp3TokenName), xp3DayNames, xp3DayShort, 0
    };
    const xp3DateTime *dt = in->dt;
    int64_t weekOfYear = 0;
    int64_t weekOfMonth = 0;
    int64_t day = 0;
    uint64_t value;
    int hour12;

    if (in->hasDate) {
        day = xp3DayNumber(dt->year, dt->month, dt->day);
        weekNumbers(dt, &weekOfYear, &weekOfMonth);
    }
    switch (marker->component) {
        case 'Y':
            /* The absolute value (F&O 3.1, 9.8.4.1) */
            if (dt->year < 0)
                value = (uint64_t) -(int64_t) dt->year;
            else
                value = (uint64_t) dt->year;
            return(writeComponent(w, in, marker, text, textLen, value,
                                  &year));
        case 'M':
            return(writeComponent(w, in, marker, text, textLen, dt->month,
                                  &month));
        case 'D':
            return(writeComponent(w, in, marker, text, textLen, dt->day,
                                  &plain));
        case 'd':
            value = (uint64_t) (day - xp3DayNumber(dt->year, 1, 1) + 1);
            return(writeComponent(w, in, marker, text, textLen, value,
                                  &plain));
        case 'F':
            value = (uint64_t) isoWeekday(day);
            return(writeComponent(w, in, marker, text, textLen, value,
                                  &weekday));
        case 'W':
            return(writeComponent(w, in, marker, text, textLen,
                                  (uint64_t) weekOfYear, &plain));
        case 'w':
            return(writeComponent(w, in, marker, text, textLen,
                                  (uint64_t) weekOfMonth, &plain));
        case 'H':
            return(writeComponent(w, in, marker, text, textLen, dt->hour,
                                  &plain));
        case 'h':
            hour12 = dt->hour % 12;
            if (hour12 == 0)
                hour12 = 12;
            return(writeComponent(w, in, marker, text, textLen,
                                  (uint64_t) hour12, &plain));
        case 'm':
            return(writeComponent(w, in, marker, text, textLen, dt->minute,
                                  &twoDigits));
        case 's':
            return(writeComponent(w, in, marker, text, textLen, dt->second,
                                  &twoDigits));
        case 'f':
            return(writeFraction(w, in, marker, text, textLen));
        case 'Z':
        case 'z':
            return(writeTimezone(w, in, marker, text, textLen));
        default:
            return(writeOther(w, in, marker));
    }
}

/*
 * Write a variable marker, given by the text between its brackets:
 * FOFD1340 if it is invalid, FOFD1350 if the value lacks its
 * component, and LIMIT for a minimum width beyond the string limit.
 * Returns 0 or -1.
 */
static int
writeMarker(xp3Writer *w, const xp3DateInput *in, const xmlChar *text,
            size_t len) {
    const char *reason = NULL;
    xp3Marker marker;
    xp3Chars chars;
    int ret = -1;

    if (decodeChars(w->call, text, len, 1, &chars) < 0)
        return(-1);
    if (parseMarker(chars.chars, chars.count, &marker, &reason) < 0) {
        markerError(w->call, in, text, len, reason);
        goto done;
    }
    if ((!in->hasDate && isOneOf(marker.component, XP3_DATE_COMPONENTS)) ||
        (!in->hasTime && isOneOf(marker.component, XP3_TIME_COMPONENTS))) {
        xp3FuncError(w->call, XP3_ERR_FOFD1350, "the picture of %s asks "
                     "for the component %c, which the value doesn't have",
                     in->name, marker.component);
        goto done;
    }
    if (marker.minWidth > XP3_STRING_MAX) {
        xp3FuncError(w->call, XP3_ERR_LIMIT, "the result of %s would be "
                     "longer than 2 GB", in->name);
        goto done;
    }
    ret = writeMarkerValue(w, in, &marker, text, len);

done:
    xmlFree(chars.chars);
    return(ret);
}

/*
 * Write a picture (F&O 3.1, 9.8.4.1): literal text, with [[ and ]] for
 * brackets, and variable markers in brackets. An unclosed [ and a ]
 * alone are FOFD1340. Returns 0 or -1.
 */
static int
writePicture(xp3Writer *w, const xp3DateInput *in, const xmlChar *picture,
             size_t len) {
    size_t pos = 0;

    while (pos < len) {
        xmlChar c = picture[pos];
        int doubled = (pos + 1 < len) && (picture[pos + 1] == c);
        size_t end;

        if (((c == '[') || (c == ']')) && doubled) {
            if (writerText(w, picture + pos, 1) < 0)
                return(-1);
            pos += 2;
        } else if (c == '[') {
            end = pos + 1;
            while ((end < len) && (picture[end] != ']'))
                end++;
            if (end == len) {
                xp3FuncError(w->call, XP3_ERR_FOFD1340, "the picture of %s "
                             "has a '[' without a ']'", in->name);
                return(-1);
            }
            if (writeMarker(w, in, picture + pos + 1, end - pos - 1) < 0)
                return(-1);
            pos = end + 1;
        } else if (c == ']') {
            xp3FuncError(w->call, XP3_ERR_FOFD1340, "the picture of %s has "
                         "a ']' that closes no variable marker; write ]] "
                         "for one", in->name);
            return(-1);
        } else {
            end = pos;
            while ((end < len) && (picture[end] != '[') &&
                   (picture[end] != ']'))
                end++;
            if (writerText(w, picture + pos, end - pos) < 0)
                return(-1);
            pos = end;
        }
    }
    return(0);
}

/*
 * Whether a language is English: the empty sequence, en or en-
 * followed by anything, in any case, as language tags are compared.
 */
static int
isEnglish(const xp3Value *language) {
    const xmlChar *str;

    if (xp3ValueCount(language) == 0)
        return(1);
    str = xp3FuncString(language);
    if ((lowerAscii(str[0]) != 'e') || (lowerAscii(str[1]) != 'n'))
        return(0);
    return((str[2] == 0) || (str[2] == '-'));
}

/* The calendar of a name in no namespace, which must be in the list of
 * F&O 3.1, 9.8.4.8. Returns 0, or -1 if it isn't. */
static int
designatedCalendar(const xmlChar *name, xp3Calendar *calendar) {
    size_t i;

    if (xmlStrEqual(name, BAD_CAST "AD")) {
        *calendar = XP3_CALENDAR_AD;
        return(0);
    }
    if (xmlStrEqual(name, BAD_CAST "ISO")) {
        *calendar = XP3_CALENDAR_ISO;
        return(0);
    }
    for (i = 0; i < sizeof(xp3OtherCalendars) / sizeof(char *); i++) {
        if (xmlStrEqual(name, BAD_CAST xp3OtherCalendars[i])) {
            *calendar = XP3_CALENDAR_OTHER;
            return(0);
        }
    }
    return(-1);
}

/*
 * Resolve an EQName (XPath 3.1, EQName), as the names of calendars and
 * decimal formats are written: Q{uri}local, prefix:local with a prefix
 * of the statically known namespaces, or an NCName in no namespace.
 * The name is changed: it holds the parts afterwards. Returns 0 with
 * *uri set to the namespace URI, or NULL for none, and *local; or -1
 * with *reason set.
 */
static int
resolveEQName(xp3FuncCall *call, xmlChar *name, const xmlChar **uri,
              const xmlChar **local, const char **reason) {
    xmlChar *colon;

    *uri = NULL;
    *local = name;
    if ((name[0] == 'Q') && (name[1] == '{')) {
        xmlChar *close = BAD_CAST strchr((const char *) name + 2, '}');
        xmlChar *open = BAD_CAST strchr((const char *) name + 2, '{');

        if ((close == NULL) || ((open != NULL) && (open < close)) ||
            !xp3IsNCName(close + 1)) {
            *reason = "it is not a valid EQName";
            return(-1);
        }
        *close = 0;
        if (close > name + 2)
            *uri = name + 2;
        *local = close + 1;
        return(0);
    }
    colon = BAD_CAST strchr((const char *) name, ':');
    if (colon == NULL) {
        if (!xp3IsNCName(name)) {
            *reason = "it is not a valid EQName";
            return(-1);
        }
        return(0);
    }
    *colon = 0;
    if (!xp3IsNCName(name) || !xp3IsNCName(colon + 1)) {
        *reason = "it is not a valid EQName";
        return(-1);
    }
    *uri = xp3FuncStaticNamespace(call, name);
    if (*uri == NULL) {
        *reason = "its prefix is not bound";
        return(-1);
    }
    *local = colon + 1;
    return(0);
}

/*
 * Copy a string argument without leading and trailing XML whitespace,
 * counting its bytes. Returns the copy, to be freed with xmlFree(), or
 * NULL after recording NO_MEMORY or the step limit.
 */
static xmlChar *
copyTrimmed(xp3FuncCall *call, const xp3Value *arg) {
    const xmlChar *str = xp3FuncString(arg);
    xmlChar *copy;
    size_t len;

    while (isXmlSpace(*str))
        str++;
    len = strlen((const char *) str);
    while ((len > 0) && isXmlSpace(str[len - 1]))
        len--;
    if (xp3FuncBytes(call, len) < 0)
        return(NULL);
    copy = xmlStrndup(str, (int) len);
    if (copy == NULL)
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
    return(copy);
}

/*
 * Resolve the name of a calendar, an EQName without leading and
 * trailing whitespace (F&O 3.1, 9.8.4.8). A name in no namespace must
 * be in the list of 9.8.4.8; one in a namespace, Q{uri}local or with a
 * prefix of the statically known namespaces, is an unsupported
 * calendar. Returns 0 if the name is valid, or -1 with *reason set.
 */
static int
resolveCalendar(xp3FuncCall *call, xmlChar *name, xp3Calendar *calendar,
                const char **reason) {
    const xmlChar *uri;
    const xmlChar *local;

    if (resolveEQName(call, name, &uri, &local, reason) < 0)
        return(-1);
    if (uri != NULL) {
        *calendar = XP3_CALENDAR_OTHER;
        return(0);
    }
    if (designatedCalendar(local, calendar) < 0) {
        *reason = "it is not a calendar in no namespace that F&O 3.1, "
                  "9.8.4.8 lists";
        return(-1);
    }
    return(0);
}

/* Read the calendar argument: AD for the empty sequence. Returns 0, or
 * -1 after recording FOFD1340 or NO_MEMORY. */
static int
parseCalendar(xp3FuncCall *call, const xp3Value *arg, const char *function,
              xp3Calendar *calendar) {
    const char *reason = NULL;
    xmlChar *name;
    int ret;

    *calendar = XP3_CALENDAR_AD;
    if (xp3ValueCount(arg) == 0)
        return(0);
    name = copyTrimmed(call, arg);
    if (name == NULL)
        return(-1);
    ret = resolveCalendar(call, name, calendar, &reason);
    if (ret < 0) {
        /* The copy was cut into parts; show the argument */
        xmlFree(name);
        name = copyTrimmed(call, arg);
        if (name == NULL)
            return(-1);
        xp3FuncError(call, XP3_ERR_FOFD1340, "invalid calendar \"%.40s\" "
                     "for %s: %s", (const char *) name, function, reason);
    }
    xmlFree(name);
    return(ret);
}

/*
 * The date formatting functions: the empty sequence for the empty
 * sequence, without looking at the other arguments, or the picture
 * formatted after the prefixes of an unsupported calendar and
 * language, in this order.
 */
static xp3Value *
formatDateTime(xp3FuncCall *call, xp3Value **args, int count,
               const char *name, int hasDate, int hasTime) {
    const xmlChar *picture = xp3FuncString(args[1]);
    size_t len = strlen((const char *) picture);
    xp3DateInput in;
    xp3StrBuf buf;
    xp3Writer w;
    int english = 1;

    if (xp3FuncSteps(call, 1) < 0)
        return(NULL);
    if (xp3ValueCount(args[0]) == 0)
        return(xp3ValueEmpty());
    if (xp3FuncBytes(call, len) < 0)
        return(NULL);
    in.dt = &args[0]->u.single.u.atomic->u.dt;
    in.hasDate = hasDate;
    in.hasTime = hasTime;
    in.calendar = XP3_CALENDAR_AD;
    in.name = name;
    if (count == 5) {
        /* The place selects nothing without a timezone database */
        english = isEnglish(args[2]);
        if (parseCalendar(call, args[3], name, &in.calendar) < 0)
            return(NULL);
    }

    xp3StrBufInit(&buf, name);
    writerInit(&w, call, &buf);
    if ((in.calendar == XP3_CALENDAR_OTHER) &&
        (writerString(&w, "[Calendar: AD]") < 0))
        goto failed;
    if (!english && (writerString(&w, "[Language: en]") < 0))
        goto failed;
    if (writePicture(&w, &in, picture, len) < 0)
        goto failed;
    if (writerFlush(&w) < 0)
        goto failed;
    return(xp3StrBufFinish(call, &buf));

failed:
    xmlFree(buf.data);
    return(NULL);
}

/**
 * fn:format-dateTime (F&O 3.1, 9.8.1): an xs:dateTime formatted by a
 * picture, with every component (9.8.4).
 *
 * @param call   the call
 * @param args   the value, xs:dateTime?, the picture, xs:string, and
 *               for #5 the language, calendar and place, xs:string?
 * @param count  2 or 5
 * @returns an xs:string or the empty sequence, or NULL after recording
 *          FOFD1340, LIMIT or NO_MEMORY
 */
xp3Value *
xp3FnFormatDateTime(xp3FuncCall *call, xp3Value **args, int count) {
    return(formatDateTime(call, args, count, "fn:format-dateTime", 1, 1));
}

/**
 * fn:format-date (F&O 3.1, 9.8.2): an xs:date formatted by a picture,
 * which may not ask for the components of a time.
 *
 * @param call   the call
 * @param args   the value, xs:date?, the picture, xs:string, and for #5
 *               the language, calendar and place, xs:string?
 * @param count  2 or 5
 * @returns an xs:string or the empty sequence, or NULL after recording
 *          FOFD1340, FOFD1350 for H, h, P, m, s or f, LIMIT or
 *          NO_MEMORY
 */
xp3Value *
xp3FnFormatDate(xp3FuncCall *call, xp3Value **args, int count) {
    return(formatDateTime(call, args, count, "fn:format-date", 1, 0));
}

/**
 * fn:format-time (F&O 3.1, 9.8.3): an xs:time formatted by a picture,
 * which may not ask for the components of a date, the calendar and the
 * era included.
 *
 * @param call   the call
 * @param args   the value, xs:time?, the picture, xs:string, and for #5
 *               the language, calendar and place, xs:string?
 * @param count  2 or 5
 * @returns an xs:string or the empty sequence, or NULL after recording
 *          FOFD1340, FOFD1350 for Y, M, D, d, F, W, w, C or E, LIMIT
 *          or NO_MEMORY
 */
xp3Value *
xp3FnFormatTime(xp3FuncCall *call, xp3Value **args, int count) {
    return(formatDateTime(call, args, count, "fn:format-time", 0, 1));
}

/* The language the formatting functions write words and names in */
#define XP3_DEFAULT_LANGUAGE "en"

/**
 * fn:default-language#0 (F&O 3.1, 15.8): the default language of the
 * dynamic context, the language the formatting functions use when none
 * is given: English, the only one they have (D52, D108).
 *
 * @param call   the call
 * @param args   none
 * @param count  0
 * @returns an xs:language, or NULL on error
 */
xp3Value *
xp3FnDefaultLanguage(xp3FuncCall *call, xp3Value **args, int count) {
    (void) args;
    (void) count;
    return(xp3FuncAtomic(call, xp3AtomicNewString(
        XP3_TYPE_LANGUAGE, BAD_CAST XP3_DEFAULT_LANGUAGE,
        sizeof(XP3_DEFAULT_LANGUAGE) - 1)));
}

/*
 * fn:format-number (F&O 3.1, 4.7)
 */

/* What a character of a picture is (F&O 3.1, 4.7.3) */
typedef enum {
    XP3_SIGN_PASSIVE = 0,
    XP3_SIGN_DIGIT,             /* a member of the decimal digit family */
    XP3_SIGN_OPTIONAL,          /* the optional digit character */
    XP3_SIGN_DECIMAL,           /* the decimal separator */
    XP3_SIGN_GROUPING,          /* the grouping separator */
    XP3_SIGN_EXPONENT           /* the exponent separator, at XPath 3.1
                                 * only, and active only between other
                                 * active characters */
} xp3PictureSign;

/*
 * A sub-picture and the variables 4.7.4 derives from it. The prefix and
 * the suffix point into the decoded picture.
 */
typedef struct {
    const int *prefix;
    size_t prefixLen;
    const int *suffix;
    size_t suffixLen;
    int scale;                  /* the power of ten the number is
                                 * multiplied by: 2 for percent, 3 for
                                 * per-mille, else 0 */
    int hasDecimalSeparator;
    size_t minInteger;          /* minimum-integer-part-size */
    size_t scaling;             /* the scaling factor of the exponent */
    size_t minFraction;         /* minimum-fractional-part-size */
    size_t maxFraction;         /* maximum-fractional-part-size */
    size_t minExponent;         /* minimum-exponent-size, 0 for none */
    xp3DigitPattern integer;    /* the zero digit and the grouping
                                 * positions of the integer part */
    xp3DigitPattern fraction;   /* those of the fraction part, kept as
                                 * the positions of their mirror image,
                                 * and never regular */
} xp3SubPicture;

/* A picture: one or two sub-pictures */
typedef struct {
    xp3SubPicture positive;
    xp3SubPicture negative;
    int hasNegative;            /* the second sub-picture was given */
} xp3NumberPicture;

/*
 * A number as its significant ASCII digits, without leading or trailing
 * zeros, and the position of the point: the value is 0.d1d2...dn times
 * 10 to the power of point. Zero has no digits.
 */
typedef struct {
    char *digits;               /* owned, NUL-terminated */
    size_t count;
    int64_t point;
} xp3NumberDigits;

static xp3PictureSign
pictureSign(int c, const xp3DecimalFormat *format, int exponents) {
    if ((c >= format->zeroDigit) && (c <= format->zeroDigit + 9))
        return(XP3_SIGN_DIGIT);
    if (c == format->digit)
        return(XP3_SIGN_OPTIONAL);
    if (c == format->decimalSeparator)
        return(XP3_SIGN_DECIMAL);
    if (c == format->groupingSeparator)
        return(XP3_SIGN_GROUPING);
    if (exponents && (c == format->exponentSeparator))
        return(XP3_SIGN_EXPONENT);
    return(XP3_SIGN_PASSIVE);
}

/* Whether a sign is active wherever it stands */
static int
isMantissaSign(xp3PictureSign sign) {
    return((sign == XP3_SIGN_DIGIT) || (sign == XP3_SIGN_OPTIONAL) ||
           (sign == XP3_SIGN_DECIMAL) || (sign == XP3_SIGN_GROUPING));
}

static int
isDigitSign(xp3PictureSign sign) {
    return((sign == XP3_SIGN_DIGIT) || (sign == XP3_SIGN_OPTIONAL));
}

static void
subPictureClear(xp3SubPicture *sub) {
    patternClear(&sub->integer);
    patternClear(&sub->fraction);
}

/*
 * The parts of a sub-picture by index: [first, last] holds the active
 * characters, the mantissa ends at mantissaEnd, the integer part at
 * integerEnd and the fraction part starts at fractionStart.
 */
typedef struct {
    const int *chars;
    size_t count;
    const xp3DecimalFormat *format;
    int exponents;              /* XPath 3.1: the exponent separator
                                 * is a sign (D60) */
    size_t first;
    size_t last;
    size_t exponent;            /* the exponent separator, or count */
    size_t decimal;             /* the decimal separator, or count */
    size_t mantissaEnd;
    size_t integerEnd;
    size_t fractionStart;
} xp3PictureParts;

static xp3PictureSign
signAt(const xp3PictureParts *parts, size_t i) {
    return(pictureSign(parts->chars[i], parts->format, parts->exponents));
}

/*
 * Find the active characters of a sub-picture: the first and last of
 * the mantissa signs, and between them at most one exponent separator,
 * which only there is one (F&O 3.1, 4.7.3). No passive character may
 * stand between active ones. Returns NULL, or the reason the picture
 * is invalid.
 */
static const char *
findActiveRange(xp3PictureParts *parts) {
    size_t count = parts->count;
    size_t i;

    parts->first = count;
    parts->last = count;
    parts->exponent = count;
    for (i = 0; i < count; i++) {
        if (!isMantissaSign(signAt(parts, i)))
            continue;
        if (parts->first == count)
            parts->first = i;
        parts->last = i;
    }
    if (parts->first == count)
        return("a sub-picture has no digit sign");
    for (i = parts->first + 1; i < parts->last; i++) {
        xp3PictureSign sign = signAt(parts, i);

        if (sign == XP3_SIGN_PASSIVE)
            return("a passive character stands between active ones");
        if (sign != XP3_SIGN_EXPONENT)
            continue;
        if (parts->exponent != count)
            return("a sub-picture has two exponent separators");
        parts->exponent = i;
    }
    return(NULL);
}

/*
 * Split the mantissa at its decimal separator, and check the exponent
 * part: only digits of the family after the separator. Returns NULL or
 * the reason the picture is invalid.
 */
static const char *
splitParts(xp3PictureParts *parts, xp3SubPicture *sub) {
    size_t i;

    parts->mantissaEnd = parts->last + 1;
    if (parts->exponent != parts->count) {
        parts->mantissaEnd = parts->exponent;
        for (i = parts->exponent + 1; i <= parts->last; i++) {
            if (signAt(parts, i) != XP3_SIGN_DIGIT)
                return("the exponent has a character that is not a "
                       "digit");
            sub->minExponent++;
        }
    }
    parts->decimal = parts->count;
    for (i = parts->first; i < parts->mantissaEnd; i++) {
        if (signAt(parts, i) != XP3_SIGN_DECIMAL)
            continue;
        if (parts->decimal != parts->count)
            return("a sub-picture has two decimal separators");
        parts->decimal = i;
    }
    parts->integerEnd = parts->mantissaEnd;
    parts->fractionStart = parts->mantissaEnd;
    if (parts->decimal != parts->count) {
        sub->hasDecimalSeparator = 1;
        parts->integerEnd = parts->decimal;
        parts->fractionStart = parts->decimal + 1;
    }
    return(NULL);
}

/* Count the percent and per-mille signs of a sub-picture into its
 * scale. Returns NULL or the reason the picture is invalid. */
static const char *
findScale(const xp3PictureParts *parts, xp3SubPicture *sub) {
    size_t signs = 0;
    size_t i;

    for (i = 0; i < parts->count; i++) {
        int c = parts->chars[i];

        if (c == parts->format->percent) {
            sub->scale = 2;
            signs++;
        } else if (c == parts->format->perMille) {
            sub->scale = 3;
            signs++;
        }
    }
    if (signs > 1)
        return("a sub-picture has more than one percent or per-mille "
               "sign");
    if ((signs > 0) && (parts->exponent != parts->count))
        return("a sub-picture has an exponent and a percent or per-mille "
               "sign");
    return(NULL);
}

/*
 * The rules on grouping separators and on the order of digit signs
 * (F&O 3.1, 4.7.3). Returns NULL or the reason the picture is invalid.
 */
static const char *
checkSigns(const xp3PictureParts *parts) {
    int digitSeen = 0;
    int optionalSeen = 0;
    size_t i;

    for (i = parts->first; i < parts->mantissaEnd; i++) {
        xp3PictureSign sign = signAt(parts, i);
        int next = (i + 1 < parts->mantissaEnd);

        if (sign != XP3_SIGN_GROUPING)
            continue;
        if (next && (signAt(parts, i + 1) == XP3_SIGN_DECIMAL))
            return("a grouping separator is next to the decimal "
                   "separator");
        if ((i > parts->first) &&
            (signAt(parts, i - 1) == XP3_SIGN_DECIMAL))
            return("a grouping separator is next to the decimal "
                   "separator");
        if (next && (signAt(parts, i + 1) == XP3_SIGN_GROUPING))
            return("two grouping separators are next to each other");
    }
    if ((parts->decimal == parts->count) &&
        (signAt(parts, parts->mantissaEnd - 1) == XP3_SIGN_GROUPING))
        return("a grouping separator ends the integer part");

    for (i = parts->first; i < parts->integerEnd; i++) {
        xp3PictureSign sign = signAt(parts, i);

        if (sign == XP3_SIGN_DIGIT)
            digitSeen = 1;
        if ((sign == XP3_SIGN_OPTIONAL) && digitSeen)
            return("an optional digit follows a digit in the integer "
                   "part");
    }
    for (i = parts->fractionStart; i < parts->mantissaEnd; i++) {
        xp3PictureSign sign = signAt(parts, i);

        if (sign == XP3_SIGN_OPTIONAL)
            optionalSeen = 1;
        if ((sign == XP3_SIGN_DIGIT) && optionalSeen)
            return("a digit follows an optional digit in the fraction "
                   "part");
    }
    return(NULL);
}

/*
 * Whether the grouping of the integer part is regular (F&O 3.1, 4.7.4),
 * and with which size: every position is a multiple of the smallest,
 * G, and every multiple of G within the digit signs has a separator.
 * The positions are those of a pattern, falling, and all different, as
 * no two separators are adjacent. A separator before the first digit
 * sign counts as a position too. Returns G, or 0 if the grouping is
 * not regular.
 */
static size_t
numberGroupSize(const xp3DigitPattern *pattern, size_t signs) {
    size_t count = pattern->separatorCount;
    size_t size;
    size_t inside = 0;
    size_t i;

    if (count == 0)
        return(0);
    size = pattern->separators[count - 1].position;
    /* The rules of 4.7.3 leave no separator at position 0 */
    if (size == 0)
        return(0);
    for (i = 0; i < count; i++) {
        size_t position = pattern->separators[i].position;

        if (position % size != 0)
            return(0);
        if (position < signs)
            inside++;
    }
    if (inside != (signs - 1) / size)
        return(0);
    return(size);
}

/*
 * Fill in the grouping positions of a part of the sub-picture, from
 * start to end: for the integer part the digit signs to the right of
 * each separator, for the fraction part those to the left, stored in
 * reverse so that the positions fall as writeDigits() reads them.
 * Returns 0, or -1 if memory ran out.
 */
static int
placeGroups(const xp3PictureParts *parts, size_t start, size_t end,
            int fraction, xp3DigitPattern *pattern, size_t *signsOut) {
    size_t signs = 0;
    size_t separators = 0;
    size_t seen = 0;
    size_t next = 0;
    size_t i;

    for (i = start; i < end; i++) {
        xp3PictureSign sign = signAt(parts, i);

        if (isDigitSign(sign))
            signs++;
        else if (sign == XP3_SIGN_GROUPING)
            separators++;
    }
    *signsOut = signs;
    pattern->zero = parts->format->zeroDigit;
    if (separators == 0)
        return(0);
    pattern->separators = xmlMalloc(separators * sizeof(xp3Separator));
    if (pattern->separators == NULL)
        return(-1);
    pattern->separatorCount = separators;
    for (i = start; i < end; i++) {
        xp3PictureSign sign = signAt(parts, i);
        size_t slot = next;

        if (isDigitSign(sign)) {
            seen++;
            continue;
        }
        if (sign != XP3_SIGN_GROUPING)
            continue;
        if (fraction) {
            slot = separators - 1 - next;
            pattern->separators[slot].position = seen;
        } else {
            pattern->separators[slot].position = signs - seen;
        }
        pattern->separators[slot].ch = parts->format->groupingSeparator;
        next++;
    }
    return(0);
}

/* Count the digits and optional digits of a part */
static void
countDigits(const xp3PictureParts *parts, size_t start, size_t end,
            size_t *digits, size_t *optional) {
    size_t i;

    *digits = 0;
    *optional = 0;
    for (i = start; i < end; i++) {
        xp3PictureSign sign = signAt(parts, i);

        if (sign == XP3_SIGN_DIGIT)
            (*digits)++;
        else if (sign == XP3_SIGN_OPTIONAL)
            (*optional)++;
    }
}

/*
 * Set the sizes of a sub-picture (F&O 3.1, 4.7.4), at every language
 * level (D60).
 */
static void
setSizes(const xp3PictureParts *parts, xp3SubPicture *sub) {
    size_t integerOptional;
    size_t fractionDigits;
    size_t fractionOptional;
    int hasExponent = (sub->minExponent > 0);

    countDigits(parts, parts->first, parts->integerEnd, &sub->minInteger,
                &integerOptional);
    countDigits(parts, parts->fractionStart, parts->mantissaEnd,
                &fractionDigits, &fractionOptional);
    sub->scaling = sub->minInteger;
    sub->minFraction = fractionDigits;
    sub->maxFraction = fractionDigits + fractionOptional;
    if ((sub->minInteger == 0) && (sub->maxFraction == 0)) {
        if (hasExponent) {
            /* The digit this adds needs a decimal separator, also
             * where the sub-picture has none: 4.7.5 would drop it and
             * multiply the mantissa by ten, but QT3 expects 0.2e0 for
             * '#e0' (D61) */
            sub->minFraction = 1;
            sub->maxFraction = 1;
            sub->hasDecimalSeparator = 1;
        } else {
            sub->minInteger = 1;
        }
    }
    if (hasExponent && (sub->minInteger == 0) && (integerOptional > 0))
        sub->minInteger = 1;
    if ((sub->minInteger == 0) && (sub->minFraction == 0))
        sub->minFraction = 1;
}

/*
 * Analyze a sub-picture (F&O 3.1, 4.7.3 and 4.7.4): check its rules and
 * set its variables. Returns XP3_ERR_OK, XP3_ERR_FODF1310 with *reason
 * set, or XP3_ERR_NO_MEMORY; the sub-picture is cleared with
 * subPictureClear() in every case.
 */
static xp3ErrCode
analyzeSubPicture(const int *chars, size_t count,
                  const xp3DecimalFormat *format, int exponents,
                  xp3SubPicture *sub, const char **reason) {
    xp3PictureParts parts;
    size_t mantissaDigits;
    size_t mantissaOptional;
    size_t integerSigns;
    size_t fractionSigns;

    memset(sub, 0, sizeof(*sub));
    memset(&parts, 0, sizeof(parts));
    parts.chars = chars;
    parts.count = count;
    parts.format = format;
    parts.exponents = exponents;
    *reason = findActiveRange(&parts);
    if (*reason == NULL)
        *reason = splitParts(&parts, sub);
    if (*reason == NULL)
        *reason = findScale(&parts, sub);
    if (*reason != NULL)
        return(XP3_ERR_FODF1310);
    countDigits(&parts, parts.first, parts.mantissaEnd, &mantissaDigits,
                &mantissaOptional);
    if (mantissaDigits + mantissaOptional == 0) {
        *reason = "the mantissa has no digit sign";
        return(XP3_ERR_FODF1310);
    }
    *reason = checkSigns(&parts);
    if (*reason != NULL)
        return(XP3_ERR_FODF1310);

    sub->prefix = chars;
    sub->prefixLen = parts.first;
    sub->suffix = chars + parts.last + 1;
    sub->suffixLen = count - parts.last - 1;
    setSizes(&parts, sub);
    if ((placeGroups(&parts, parts.first, parts.integerEnd, 0,
                     &sub->integer, &integerSigns) < 0) ||
        (placeGroups(&parts, parts.fractionStart, parts.mantissaEnd, 1,
                     &sub->fraction, &fractionSigns) < 0))
        return(XP3_ERR_NO_MEMORY);
    sub->integer.groupSize = numberGroupSize(&sub->integer, integerSigns);
    return(XP3_ERR_OK);
}

/*
 * Analyze a picture: split it at the pattern separator, of which there
 * may be one, and analyze each sub-picture. Returns as
 * analyzeSubPicture(); the picture is cleared with pictureClear().
 */
static xp3ErrCode
analyzePicture(const int *chars, size_t count,
               const xp3DecimalFormat *format, int exponents,
               xp3NumberPicture *picture, const char **reason) {
    size_t separator = count;
    xp3ErrCode err;
    size_t i;

    memset(picture, 0, sizeof(*picture));
    for (i = 0; i < count; i++) {
        if (chars[i] != format->patternSeparator)
            continue;
        if (separator != count) {
            *reason = "it has more than one pattern separator";
            return(XP3_ERR_FODF1310);
        }
        separator = i;
    }
    err = analyzeSubPicture(chars, separator, format, exponents,
                            &picture->positive, reason);
    if ((err != XP3_ERR_OK) || (separator == count))
        return(err);
    picture->hasNegative = 1;
    return(analyzeSubPicture(chars + separator + 1, count - separator - 1,
                             format, exponents, &picture->negative,
                             reason));
}

static void
pictureClear(xp3NumberPicture *picture) {
    subPictureClear(&picture->positive);
    subPictureClear(&picture->negative);
}

/*
 * Numbers as digits
 */

/* Drop the trailing zeros of a number's digits, and its point if it is
 * zero */
static void
trimDigits(xp3NumberDigits *num) {
    while ((num->count > 0) && (num->digits[num->count - 1] == '0'))
        num->count--;
    num->digits[num->count] = 0;
    if (num->count == 0)
        num->point = 0;
}

/*
 * The digits of the absolute value of a decimal, exactly: its string,
 * such as "-1234.5" or "0.001", without sign, point and leading zeros.
 * Returns 0, or -1 if memory ran out.
 */
static int
decimalDigits(const xp3Decimal *dec, xp3NumberDigits *num) {
    xmlChar *text = xp3DecimalToString(dec);
    size_t integerDigits = 0;
    int pointSeen = 0;
    size_t leading = 0;
    size_t count = 0;
    size_t i;

    num->digits = (char *) text;
    num->count = 0;
    num->point = 0;
    if (text == NULL)
        return(-1);
    for (i = 0; text[i] != 0; i++) {
        if (text[i] == '.') {
            pointSeen = 1;
            continue;
        }
        if ((text[i] < '0') || (text[i] > '9'))
            continue;
        num->digits[count] = (char) text[i];
        count++;
        if (!pointSeen)
            integerDigits++;
    }
    while ((leading < count) && (num->digits[leading] == '0'))
        leading++;
    memmove(num->digits, num->digits + leading, count - leading);
    num->count = count - leading;
    num->point = (int64_t) integerDigits - (int64_t) leading;
    trimDigits(num);
    return(0);
}

/*
 * The digits of the absolute value of a finite double or float: the
 * fewest that convert back to it (F&O 3.1, 4.7.5, D59), not its exact
 * value. Returns 0, or -1 if memory ran out.
 */
static int
binaryDigits(double value, int isFloat, xp3NumberDigits *num) {
    char digits[XP3_SHORTEST_DIGITS_BUF];
    int exponent = 0;
    int count = 0;

    num->count = 0;
    num->point = 0;
    if (value != 0)
        count = xp3DoubleShortestDigits(fabs(value), isFloat, digits,
                                        &exponent);
    digits[count] = 0;
    num->digits = xmlMalloc((size_t) count + 1);
    if (num->digits == NULL)
        return(-1);
    memcpy(num->digits, digits, (size_t) count + 1);
    num->count = (size_t) count;
    num->point = (int64_t) exponent + 1;
    trimDigits(num);
    return(0);
}

/*
 * Round a number half to even to at most maxFraction digits after the
 * point, as fn:round-half-to-even does, without a limit on its digits
 * (F&O 3.1, 4.7.5).
 */
static void
roundDigits(xp3NumberDigits *num, size_t maxFraction) {
    int64_t keep = num->point + (int64_t) maxFraction;
    size_t kept;
    int first;
    int up;
    size_t i;

    if ((num->count == 0) || (keep >= (int64_t) num->count))
        return;
    if (keep < 0) {
        /* Below half a unit of the last place kept */
        num->count = 0;
        trimDigits(num);
        return;
    }
    kept = (size_t) keep;
    first = num->digits[kept] - '0';
    up = (first > 5);
    if ((first == 5) && (kept + 1 < num->count)) {
        /* The digits never end in 0, so anything after the 5 makes it
         * more than half */
        up = 1;
    } else if (first == 5) {
        /* Half: to the even digit, and nothing kept is a 0 */
        int previous = 0;

        if (kept > 0)
            previous = num->digits[kept - 1] - '0';
        up = (previous % 2 == 1);
    }
    num->count = kept;
    if (!up) {
        trimDigits(num);
        return;
    }
    i = kept;
    while (i > 0) {
        i--;
        if (num->digits[i] != '9') {
            num->digits[i]++;
            trimDigits(num);
            return;
        }
        num->digits[i] = '0';
    }
    /* All nines, or nothing kept: the next power of ten */
    num->digits[0] = '1';
    num->count = 1;
    num->point++;
    trimDigits(num);
}

/*
 * Writing a number
 */

/* Write code points of a picture. Returns 0 or -1. */
static int
writeCodePoints(xp3Writer *w, const int *chars, size_t count) {
    size_t i;

    for (i = 0; i < count; i++) {
        if (writerChar(w, chars[i]) < 0)
            return(-1);
    }
    return(0);
}

/*
 * Write an exponent (F&O 3.1, 4.7.5): the exponent separator, the minus
 * sign if it is negative, and its digits, padded with zeros to the
 * minimum exponent size. Returns 0 or -1.
 */
static int
writeExponent(xp3Writer *w, const xp3SubPicture *sub,
              const xp3DecimalFormat *format, int64_t exponent) {
    xp3DigitPattern plain;
    char digits[32];
    uint64_t magnitude = (uint64_t) exponent;
    size_t leading = 0;
    size_t len;

    if (writerChar(w, format->exponentSeparator) < 0)
        return(-1);
    if (exponent < 0) {
        if (writerChar(w, format->minusSign) < 0)
            return(-1);
        magnitude = (uint64_t) -exponent;
    }
    snprintf(digits, sizeof(digits), "%llu", (unsigned long long) magnitude);
    len = strlen(digits);
    if (sub->minExponent > len)
        leading = sub->minExponent - len;
    patternOne(&plain);
    plain.zero = format->zeroDigit;
    return(writeDigits(w, &plain, leading, digits, len, 0, 0));
}

/*
 * Write a finite number in a sub-picture (F&O 3.1, 4.7.5): scaled to a
 * mantissa and an exponent if the sub-picture has one, rounded half to
 * even to the maximum fraction size, padded to the minimum sizes, and
 * grouped. The decimal separator is left out when no digit follows it.
 * The digits are changed. Returns 0 or -1.
 */
static int
writeMantissa(xp3Writer *w, const xp3SubPicture *sub,
              const xp3DecimalFormat *format, xp3NumberDigits *num) {
    int64_t exponent = 0;
    size_t integerDigits = 0;
    size_t integerZeros = 0;
    size_t fractionZeros = 0;
    size_t fractionDigits;
    size_t integerLen;
    size_t fractionLen;
    size_t leading = 0;
    size_t trailing = 0;

    /* The mantissa has as many digits before the point as the scaling
     * factor; zero stays zero, with the exponent 0 */
    if ((sub->minExponent > 0) && (num->count > 0)) {
        exponent = num->point - (int64_t) sub->scaling;
        num->point = (int64_t) sub->scaling;
    }
    roundDigits(num, sub->maxFraction);

    if (num->point <= 0) {
        fractionZeros = (size_t) -num->point;
    } else if ((uint64_t) num->point >= num->count) {
        integerDigits = num->count;
        integerZeros = (size_t) num->point - num->count;
    } else {
        integerDigits = (size_t) num->point;
    }
    fractionDigits = num->count - integerDigits;
    integerLen = integerDigits + integerZeros;
    fractionLen = fractionZeros + fractionDigits;
    if (sub->minInteger > integerLen)
        leading = sub->minInteger - integerLen;
    if (sub->minFraction > fractionLen)
        trailing = sub->minFraction - fractionLen;

    if (writeDigits(w, &sub->integer, leading, num->digits, integerDigits,
                    integerZeros, 0) < 0)
        return(-1);
    if (sub->hasDecimalSeparator && (fractionLen + trailing > 0) &&
        (writerChar(w, format->decimalSeparator) < 0))
        return(-1);
    if (writeDigits(w, &sub->fraction, fractionZeros,
                    num->digits + integerDigits, fractionDigits, trailing,
                    1) < 0)
        return(-1);
    if (sub->minExponent > 0)
        return(writeExponent(w, sub, format, exponent));
    return(0);
}

/* The value of fn:format-number: a decimal, or a double or float */
typedef struct {
    const xp3Decimal *dec;      /* NULL for a double or float */
    double binary;              /* a double, or a float stored in one */
    int isFloat;
    int negative;               /* below zero, or negative zero */
} xp3NumberValue;

/* Read the value argument; the empty sequence is NaN (F&O 3.1, 4.7.2) */
static void
readNumber(const xp3Value *arg, xp3NumberValue *value) {
    const xp3Atomic *atomic;

    memset(value, 0, sizeof(*value));
    value->binary = xp3DoubleNaN();
    if (xp3ValueCount(arg) == 0)
        return;
    atomic = arg->u.single.u.atomic;
    switch (xp3TypeRepresentation(atomic->type)) {
        case XP3_REP_DECIMAL:
            value->dec = atomic->u.dec;
            value->negative = (xp3DecimalSign(atomic->u.dec) < 0);
            return;
        case XP3_REP_FLOAT:
            value->binary = atomic->u.f;
            value->isFloat = 1;
            break;
        default:
            value->binary = atomic->u.d;
            break;
    }
    value->negative = (signbit(value->binary) != 0);
}

/*
 * A double or float multiplied by 100 or 1000 in its own type, so that
 * it may overflow to infinity (F&O 3.1, 4.7.5)
 */
static double
scaleBinary(double value, int isFloat, int scale) {
    double factor = 100.0;

    if (scale == 3)
        factor = 1000.0;
    if (isFloat) {
        float single = (float) value;
        float product = single * (float) factor;

        return(product);
    }
    return(value * factor);
}

/*
 * Write the number of a value in a sub-picture, after its percent or
 * per-mille scaling: infinity, or the digits. Returns 0 or -1.
 */
static int
writeNumberPart(xp3Writer *w, const xp3SubPicture *sub,
                const xp3DecimalFormat *format, const xp3NumberValue *value) {
    xp3NumberDigits num;
    double binary = value->binary;
    int ret;

    if (value->dec != NULL) {
        if (decimalDigits(value->dec, &num) < 0) {
            xp3FuncError(w->call, XP3_ERR_NO_MEMORY, NULL);
            return(-1);
        }
        if (num.count > 0)
            num.point += sub->scale;
    } else {
        if (sub->scale > 0)
            binary = scaleBinary(binary, value->isFloat, sub->scale);
        if (isinf(binary)) {
            return(writerText(w, format->infinity,
                              strlen((const char *) format->infinity)));
        }
        if (binaryDigits(binary, value->isFloat, &num) < 0) {
            xp3FuncError(w->call, XP3_ERR_NO_MEMORY, NULL);
            return(-1);
        }
    }
    ret = writeMantissa(w, sub, format, &num);
    xmlFree(num.digits);
    return(ret);
}

/*
 * Write a value in a picture (F&O 3.1, 4.7.5): NaN alone, without
 * prefix and suffix; a negative value, negative zero included, in the
 * negative sub-picture, or in the positive one after the minus sign.
 * Returns 0 or -1.
 */
static int
writeNumberValue(xp3Writer *w, const xp3NumberPicture *picture,
                 const xp3DecimalFormat *format, const xp3NumberValue *value) {
    const xp3SubPicture *sub = &picture->positive;

    if ((value->dec == NULL) && isnan(value->binary))
        return(writerText(w, format->nan,
                          strlen((const char *) format->nan)));
    if (value->negative && picture->hasNegative)
        sub = &picture->negative;
    if (value->negative && !picture->hasNegative &&
        (writerChar(w, format->minusSign) < 0))
        return(-1);
    if (writeCodePoints(w, sub->prefix, sub->prefixLen) < 0)
        return(-1);
    if (writeNumberPart(w, sub, format, value) < 0)
        return(-1);
    return(writeCodePoints(w, sub->suffix, sub->suffixLen));
}

/*
 * The decimal format of a call (F&O 3.1, 4.7.2): the unnamed one for
 * fn:format-number#2 and the empty sequence, else the one the third
 * argument names, an EQName after its whitespace is removed, with
 * prefixes of the statically known namespaces. Returns the format, or
 * NULL after recording FODF1280 or NO_MEMORY.
 */
static const xp3DecimalFormat *
callDecimalFormat(xp3FuncCall *call, xp3Value **args, int count) {
    const xp3DecimalFormat *format = NULL;
    const char *reason = NULL;
    const xmlChar *uri;
    const xmlChar *local;
    xmlChar *name;

    if ((count < 3) || (xp3ValueCount(args[2]) == 0))
        return(xp3FuncDecimalFormat(call, NULL, NULL));
    name = copyTrimmed(call, args[2]);
    if (name == NULL)
        return(NULL);
    if (resolveEQName(call, name, &uri, &local, &reason) == 0) {
        format = xp3FuncDecimalFormat(call, uri, local);
        if (format == NULL)
            reason = "no decimal format of that name is declared";
    }
    if (format == NULL)
        xp3FuncError(call, XP3_ERR_FODF1280, "invalid decimal format name "
                     "\"%.40s\" for fn:format-number: %s",
                     (const char *) xp3FuncString(args[2]), reason);
    xmlFree(name);
    return(format);
}

/**
 * fn:format-number (F&O 3.1, 4.7.2): a number formatted by a picture
 * and a decimal format of the static context. Decimals are formatted
 * exactly at any size, doubles and floats from the fewest digits that
 * convert back to them (D59). The rules of F&O 3.1 apply at every
 * level, but before XPath 3.1 there is no exponent separator, so the
 * character is passive (D60).
 *
 * @param call   the call
 * @param args   the value, xs:numeric?, the picture, xs:string, and for
 *               #3 the name of the decimal format, xs:string?
 * @param count  2 or 3
 * @returns an xs:string, or NULL after recording FODF1280 for a name
 *          that is invalid or not declared, FODF1310 for an invalid
 *          picture, LIMIT or NO_MEMORY
 */
xp3Value *
xp3FnFormatNumber(xp3FuncCall *call, xp3Value **args, int count) {
    const xmlChar *picture = xp3FuncString(args[1]);
    size_t pictureLen = strlen((const char *) picture);
    int exponents = (xp3FuncLevel(call) >= XP3_XPATH_31);
    const xp3DecimalFormat *format;
    const char *reason = NULL;
    xp3NumberPicture analyzed;
    xp3NumberValue value;
    xp3Chars chars;
    xp3StrBuf buf;
    xp3Writer w;
    xp3Value *result = NULL;
    xp3ErrCode err;

    memset(&analyzed, 0, sizeof(analyzed));
    xp3StrBufInit(&buf, "fn:format-number");
    if (xp3FuncSteps(call, 1) < 0)
        return(NULL);
    if (xp3FuncBytes(call, pictureLen) < 0)
        return(NULL);
    format = callDecimalFormat(call, args, count);
    if (format == NULL)
        return(NULL);
    if (decodeChars(call, picture, pictureLen, 0, &chars) < 0)
        return(NULL);
    err = analyzePicture(chars.chars, chars.count, format, exponents,
                         &analyzed, &reason);
    if (err == XP3_ERR_NO_MEMORY) {
        xp3FuncError(call, err, NULL);
        goto done;
    }
    if (err != XP3_ERR_OK) {
        xp3FuncError(call, err, "invalid picture \"%.40s\" for "
                     "fn:format-number: %s", (const char *) picture,
                     reason);
        goto done;
    }

    readNumber(args[0], &value);
    writerInit(&w, call, &buf);
    if (writeNumberValue(&w, &analyzed, format, &value) < 0)
        goto done;
    if (writerFlush(&w) < 0)
        goto done;
    result = xp3StrBufFinish(call, &buf);

done:
    xmlFree(buf.data);
    xmlFree(chars.chars);
    pictureClear(&analyzed);
    return(result);
}
