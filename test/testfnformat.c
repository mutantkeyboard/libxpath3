/*
 * testfnformat.c: tests for fn:format-integer, fn:format-number,
 * fn:format-date, fn:format-time and fn:format-dateTime
 *
 * Expected results come from the examples of F&O 3.1, 4.6.1, 4.7 and
 * 9.8, then from QT3, then from measurements of Saxon-HE 12.5 where
 * neither decides; the cases where libxpath3 differs from Saxon on
 * purpose say so (doc/DESIGN.md, D52 to D61). Results are compared as
 * "type:string value", "" for the empty sequence, or "error:CODE", and
 * every case is evaluated optimized and without optimizing, which must
 * agree.
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <libxml/parser.h>
#include <libxml/xmlmemory.h>

#include <libxpath3/xpath3.h>
#include "private/xp3ast.h"
#include "private/xp3chars.h"
#include "private/xp3context.h"
#include "private/xp3static.h"
#include "private/xp3unicode.h"
#include "testalloc.h"
#include "testtap.h"

/* Characters outside ASCII, as UTF-8 */
#define AR0 "\xD9\xA0"          /* U+0660, Arabic-Indic digit zero */
#define AR1 "\xD9\xA1"
#define AR2 "\xD9\xA2"
#define AR3 "\xD9\xA3"
#define AR4 "\xD9\xA4"
#define AR5 "\xD9\xA5"
#define TH0 "\xE0\xB9\x90"      /* U+0E50, Thai digit zero */
#define TH1 "\xE0\xB9\x91"
#define TH2 "\xE0\xB9\x92"
#define TH3 "\xE0\xB9\x93"
#define TH7 "\xE0\xB9\x97"
#define TH9 "\xE0\xB9\x99"
#define FW1 "\xEF\xBC\x91"      /* U+FF11, fullwidth digit one */
#define FW2 "\xEF\xBC\x92"
#define MA0 "\xF0\x9D\x9F\x98"  /* U+1D7D8, double-struck digit zero */
#define MA1 "\xF0\x9D\x9F\x99"
#define MA2 "\xF0\x9D\x9F\x9A"
#define MA3 "\xF0\x9D\x9F\x9B"
#define MA4 "\xF0\x9D\x9F\x9C"
#define OS0 "\xF0\x90\x92\xA0"  /* U+104A0, Osmanya digit zero */
#define OS1 "\xF0\x90\x92\xA1"
#define OS2 "\xF0\x90\x92\xA2"
#define OS3 "\xF0\x90\x92\xA3"
#define OS4 "\xF0\x90\x92\xA4"
#define AEGEAN "\xF0\x90\x84\x80" /* U+10100, a grouping separator */
#define ALPHA "\xCE\xB1"
#define EPSILON "\xCE\xB5"
#define SIGMA "\xCF\x83"
#define CAP_ALPHA "\xCE\x91"
#define CAP_EPSILON "\xCE\x95"
#define CIRCLED_0 "\xE2\x93\xAA"
#define CIRCLED_1 "\xE2\x91\xA0"
#define CIRCLED_5 "\xE2\x91\xA4"
#define CIRCLED_25 "\xE3\x89\x95"
#define CIRCLED_50 "\xE3\x8A\xBF"
#define PAREN_1 "\xE2\x91\xB4"
#define PAREN_5 "\xE2\x91\xB8"
#define PAREN_20 "\xE2\x92\x87"
#define STOP_1 "\xE2\x92\x88"
#define STOP_5 "\xE2\x92\x8C"
#define CJK_1 "\xE4\xB8\x80"    /* U+4E00, not supported */
#define AR6 "\xD9\xA6"
#define AR9 "\xD9\xA9"
#define PER_MILLE "\xE2\x80\xB0"
#define MINUS "\xE2\x88\x92"     /* U+2212, minus sign */
#define PRIME "\xCA\xB9"          /* U+02B9, modifier letter prime */
#define MIDDOT "\xC2\xB7"         /* U+00B7, middle dot */
#define CURRENCY "\xC2\xA4"       /* U+00A4, currency sign */
#define SMILE "\xF0\x9F\x98\x80"  /* U+1F600, outside the BMP */

/* The value of most date cases: a Thursday, at +01:00 */
#define FD(picture) "format-date(xs:date('2026-03-05+01:00'), '" picture "')"
#define FDT(value, picture) \
    "format-dateTime(xs:dateTime('" value "'), '" picture "')"
#define FT(value, picture) "format-time(xs:time('" value "'), '" picture "')"
#define FD5(picture, rest) \
    "format-date(xs:date('2026-03-05+01:00'), '" picture "', " rest ")"

static void
check(int cond, const char *what) {
    xp3TestCheck(cond, what);
}

/*
 * Evaluating
 */

/* A result as "type:value" for each item, separated by spaces */
static void
describe(const xp3Sequence *seq, char *out, size_t size) {
    size_t i;

    out[0] = 0;
    for (i = 0; i < xp3SequenceLength(seq); i++) {
        int type = xp3SequenceAtomicType(seq, i);
        xmlChar *value = xp3SequenceStringValue(seq, i);
        size_t used = strlen(out);
        const char *space = "";

        if (value == NULL) {
            snprintf(out, size, "error:NO_MEMORY");
            return;
        }
        if (used > 0)
            space = " ";
        snprintf(out + used, size - used, "%s%s:%s", space,
                 (const char *) xp3AtomicTypeName((xp3AtomicType) type),
                 (const char *) value);
        xmlFree(value);
    }
}

/* Compile and evaluate, and describe the result or the error */
static void
run(const xp3StaticContext *sctx, xp3DynamicContext *ctx, const char *expr,
    char *out, size_t size) {
    xp3Error *err = NULL;
    xp3Expr *compiled = xp3Compile(sctx, BAD_CAST expr, &err);
    xp3Sequence *result = NULL;

    if (compiled != NULL)
        result = xp3Evaluate(compiled, ctx, &err);
    if (result != NULL)
        describe(result, out, size);
    else
        snprintf(out, size, "error:%s", (const char *) xp3ErrorCode(err));
    xp3FreeSequence(result);
    xp3FreeExpr(compiled);
    xp3ErrorFree(err);
}

typedef struct {
    const char *expr;
    const char *expected;
} xp3EvalCase;

static xp3StaticContext *optimized;
static xp3StaticContext *plain;
static xp3DynamicContext *dynamic;

/* Evaluate an expression optimized and without optimizing */
static void
checkEval(const char *expr, const char *expected) {
    char actual[2048];

    run(optimized, dynamic, expr, actual, sizeof(actual));
    if (strcmp(actual, expected) != 0)
        xp3TestFail("%s\n  expected: %s\n  actual:   %s", expr, expected,
                    actual);
    run(plain, dynamic, expr, actual, sizeof(actual));
    if (strcmp(actual, expected) != 0)
        xp3TestFail("%s, not optimized\n  expected: %s\n  actual:   %s",
                    expr, expected, actual);
}

static void
checkCases(const xp3EvalCase *cases, size_t count) {
    size_t i;

    for (i = 0; i < count; i++)
        checkEval(cases[i].expr, cases[i].expected);
}

#define CHECK_CASES(cases) \
    checkCases(cases, sizeof(cases) / sizeof((cases)[0]))

/*
 * fn:format-integer (F&O 3.1, 4.6.1)
 */

static const xp3EvalCase integerSpecCases[] = {
    /* The examples of 4.6.1 */
    { "format-integer(123, '0000')", "string:0123" },
    { "format-integer(21, '1;o', 'en')", "string:21st" },
    { "format-integer(7, 'a')", "string:g" },
    { "format-integer(57, 'I')", "string:LVII" },
    { "format-integer(1234, '#;##0;')", "string:1;234" },
    { "format-integer(123, 'w')", "string:one hundred and twenty three" },
    /* The notes on decimal digit patterns */
    { "format-integer(1000000, \"0'000\")", "string:1'000'000" },
    { "format-integer(15, \"0'000\")", "string:0'015" },
    { "format-integer(1000000, \"#'##0\")", "string:1'000'000" },
    { "format-integer(15, \"#'##0\")", "string:15" },
    { "format-integer(300, '01')", "string:300" },
    { "format-integer(3, '01')", "string:03" },
    { "format-integer(3, '00')", "string:03" },
    { "format-integer(3, '99')", "string:03" },
    { "format-integer(1, '" AR1 "')", "string:" AR1 },
    /* The empty sequence */
    { "format-integer((), '1')", "string:" },
    { "format-integer((), 'Ww')", "string:" },
    { "format-integer((), 'w', 'de')", "string:" }
};

static const xp3EvalCase integerDecimalCases[] = {
    { "format-integer(0, '1')", "string:0" },
    { "format-integer(-5, '1')", "string:-5" },
    { "format-integer(-123, '99999')", "string:-00123" },
    { "format-integer(12, '0000')", "string:0012" },
    { "format-integer(5, '#')", "string:5" },
    { "format-integer(1234567, '1')", "string:1234567" },
    /* Regular grouping repeats to the left */
    { "format-integer(1234567, '#,##0')", "string:1,234,567" },
    { "format-integer(1234567, '0,000')", "string:1,234,567" },
    { "format-integer(1234567, '#,###,##0')", "string:1,234,567" },
    { "format-integer(1234567, '0.000')", "string:1.234.567" },
    { "format-integer(1234567, '##,00')", "string:1,23,45,67" },
    { "format-integer(1234, '0-0')", "string:1-2-3-4" },
    { "format-integer(1234567, '0 000')", "string:1 234 567" },
    { "format-integer(12345678901, '# 000')", "string:12 345 678 901" },
    { "format-integer(123456789, '00,00,00')", "string:1,23,45,67,89" },
    { "format-integer(5, '1 2')", "string:0 5" },
    { "format-integer(15, '0,000')", "string:0,015" },
    /* Irregular grouping doesn't */
    { "format-integer(1234567, '1,00,000')", "string:12,34,567" },
    { "format-integer(123456789, '0,0,00,0')", "string:12345,6,78,9" },
    { "format-integer(123456789, '000,00,00')", "string:12345,67,89" },
    { "format-integer(602347826, '#(000)000-000')", "string:602)347-826" },
    { "format-integer(1500000, '###" AEGEAN "0,00')",
      "string:1500" AEGEAN "0,00" },
    { "format-integer(150000, '##.000')", "string:150.000" },
    /* Integers of any size */
    { "format-integer(12345678901234567890123, '#,##0')",
      "string:12,345,678,901,234,567,890,123" },
    { "format-integer(-12345678901234567890123, '0')",
      "string:-12345678901234567890123" },
    /* Digit families, also outside the BMP */
    { "format-integer(1234, '" AR1 "')", "string:" AR1 AR2 AR3 AR4 },
    { "format-integer(1234, '" AR0 AR0 AR0 AR0 AR0 AR0 "')",
      "string:" AR0 AR0 AR1 AR2 AR3 AR4 },
    { "format-integer(12, '" FW1 "')", "string:" FW1 FW2 },
    { "format-integer(1234, '" MA0 "')", "string:" MA1 MA2 MA3 MA4 },
    { "format-integer(1234, '#," OS0 OS0 OS0 "')",
      "string:" OS1 "," OS2 OS3 OS4 },
    { "format-integer(2003, '" TH0 TH0 TH0 TH1 "')",
      "string:" TH2 TH0 TH0 TH3 },
    /* Ordinals with digits */
    { "format-integer(1, '1;o')", "string:1st" },
    { "format-integer(2, '1;o')", "string:2nd" },
    { "format-integer(3, '1;o')", "string:3rd" },
    { "format-integer(4, '1;o')", "string:4th" },
    { "format-integer(11, '1;o')", "string:11th" },
    { "format-integer(12, '1;o')", "string:12th" },
    { "format-integer(13, '1;o')", "string:13th" },
    { "format-integer(21, '1;o')", "string:21st" },
    { "format-integer(111, '1;o')", "string:111th" },
    { "format-integer(112, '1;o')", "string:112th" },
    { "format-integer(1001, '#,##0;o')", "string:1,001st" },
    { "format-integer(-1, '1;o')", "string:-1st" },
    { "format-integer(0, '1;o')", "string:0th" },
    { "format-integer(1, '01;o')", "string:01st" },
    { "format-integer(-8500, '#,##1;o')", "string:-8,500th" },
    { "format-integer(2, '" AR1 ";o')", "string:" AR2 "nd" }
};

static const xp3EvalCase integerSequenceCases[] = {
    /* Letters */
    { "format-integer(1, 'a')", "string:a" },
    { "format-integer(26, 'a')", "string:z" },
    { "format-integer(27, 'a')", "string:aa" },
    { "format-integer(703, 'A')", "string:AAA" },
    { "format-integer(-3, 'a')", "string:-c" },
    { "format-integer(999999999999999999, 'a')", "string:jlktwhmjdbnim" },
    /* Outside the range of a sequence: as the token 1 */
    { "format-integer(0, 'a')", "string:0" },
    { "format-integer(0, 'A')", "string:0" },
    { "format-integer(1000000000000000000, 'a')",
      "string:1000000000000000000" },
    /* Roman numerals, up to 9999 */
    { "format-integer(1, 'i')", "string:i" },
    { "format-integer(4, 'i')", "string:iv" },
    { "format-integer(1994, 'I')", "string:MCMXCIV" },
    { "format-integer(3999, 'i')", "string:mmmcmxcix" },
    { "format-integer(4000, 'I')", "string:MMMM" },
    { "format-integer(9999, 'I')", "string:MMMMMMMMMCMXCIX" },
    { "format-integer(10000, 'I')", "string:10000" },
    { "format-integer(0, 'i')", "string:0" },
    { "format-integer(-4, 'i')", "string:-iv" },
    { "format-integer(4, 'i;o')", "string:iv" },
    /* Greek letters, without the final sigma */
    { "format-integer(5, '" ALPHA "')", "string:" EPSILON },
    { "format-integer(5, '" CAP_ALPHA "')", "string:" CAP_EPSILON },
    { "format-integer(18, '" ALPHA "')", "string:" SIGMA },
    { "format-integer(25, '" ALPHA "')", "string:" ALPHA ALPHA },
    { "format-integer(0, '" ALPHA "')", "string:0" },
    /* Enclosed digits, zero only where Unicode has it */
    { "format-integer(5, '" CIRCLED_1 "')", "string:" CIRCLED_5 },
    { "format-integer(25, '" CIRCLED_1 "')", "string:" CIRCLED_25 },
    { "format-integer(50, '" CIRCLED_1 "')", "string:" CIRCLED_50 },
    { "format-integer(0, '" CIRCLED_1 "')", "string:" CIRCLED_0 },
    { "format-integer(51, '" CIRCLED_1 "')", "string:51" },
    { "format-integer(-5, '" CIRCLED_1 "')", "string:-" CIRCLED_5 },
    { "format-integer(5, '" PAREN_1 "')", "string:" PAREN_5 },
    { "format-integer(20, '" PAREN_1 "')", "string:" PAREN_20 },
    { "format-integer(21, '" PAREN_1 "')", "string:21" },
    { "format-integer(0, '" PAREN_1 "')", "string:0" },
    { "format-integer(5, '" STOP_1 "')", "string:" STOP_5 },
    { "format-integer(21, '" STOP_1 "')", "string:21" },
    /* Any other token, as 1; Saxon has a few more sequences and reads
     * Www and aa as Ww and a */
    { "format-integer(5, 'x')", "string:5" },
    { "format-integer(5, 'Www')", "string:5" },
    { "format-integer(5, 'wW')", "string:5" },
    { "format-integer(5, 'aa')", "string:5" },
    { "format-integer(5, 'ii')", "string:5" },
    { "format-integer(5, 'one')", "string:5" },
    { "format-integer(5, '" CJK_1 "')", "string:5" },
    { "format-integer(1234, ' ')", "string:1234" },
    { "format-integer(1500000, '#a')", "string:1500000" },
    { "format-integer(1234, '()Ww;o')", "string:1234th" }
};

static const xp3EvalCase integerWordCases[] = {
    { "format-integer(0, 'w')", "string:zero" },
    { "format-integer(0, 'Ww')", "string:Zero" },
    { "format-integer(1, 'w')", "string:one" },
    { "format-integer(13, 'w')", "string:thirteen" },
    { "format-integer(21, 'w')", "string:twenty one" },
    { "format-integer(40, 'w')", "string:forty" },
    { "format-integer(100, 'w')", "string:one hundred" },
    { "format-integer(101, 'w')", "string:one hundred and one" },
    { "format-integer(1115, 'w')",
      "string:one thousand one hundred and fifteen" },
    { "format-integer(2026, 'Ww')", "string:Two Thousand and Twenty Six" },
    { "format-integer(1234, 'W')",
      "string:ONE THOUSAND TWO HUNDRED AND THIRTY FOUR" },
    { "format-integer(1000000, 'Ww')", "string:One Million" },
    { "format-integer(-21, 'w')", "string:-twenty one" },
    { "format-integer(1000000050, 'w')", "string:one billion and fifty" },
    { "format-integer(1000005000, 'w')", "string:one billion five thousand" },
    { "format-integer(123456789012, 'w')",
      "string:one hundred and twenty three billion four hundred and fifty "
      "six million seven hundred and eighty nine thousand and twelve" },
    /* The short scale, up to 10^36 - 1 (D53) */
    { "format-integer(1000000000000000000, 'w')",
      "string:one quintillion" },
    { "format-integer(1000000000000000000000, 'w')",
      "string:one sextillion" },
    { "format-integer(2000000000000000000000000000000000, 'Ww')",
      "string:Two Decillion" },
    { "format-integer(999999999999999999999999999999999999, 'w')",
      "string:nine hundred and ninety nine decillion nine hundred and "
      "ninety nine nonillion nine hundred and ninety nine octillion nine "
      "hundred and ninety nine septillion nine hundred and ninety nine "
      "sextillion nine hundred and ninety nine quintillion nine hundred "
      "and ninety nine quadrillion nine hundred and ninety nine trillion "
      "nine hundred and ninety nine billion nine hundred and ninety nine "
      "million nine hundred and ninety nine thousand nine hundred and "
      "ninety nine" },
    { "format-integer(1000000000000000000000000000000000000, 'w')",
      "string:1000000000000000000000000000000000000" },
    { "format-integer(-1000000000000000000000000000000000000, 'w;o')",
      "string:-1000000000000000000000000000000000000th" },
    /* Ordinals */
    { "format-integer(1, 'w;o')", "string:first" },
    { "format-integer(2, 'w;o')", "string:second" },
    { "format-integer(3, 'w;o')", "string:third" },
    { "format-integer(12, 'Ww;o')", "string:Twelfth" },
    { "format-integer(20, 'w;o')", "string:twentieth" },
    { "format-integer(21, 'W;o')", "string:TWENTY-FIRST" },
    { "format-integer(21, 'Ww;o')", "string:Twenty-First" },
    { "format-integer(100, 'w;o')", "string:one hundredth" },
    { "format-integer(101, 'w;o')", "string:one hundred and first" },
    { "format-integer(0, 'w;o')", "string:zeroth" },
    { "format-integer(1000000, 'w;o')", "string:one millionth" },
    { "format-integer(2000, 'Ww;o')", "string:Two Thousandth" },
    { "format-integer(1000001, 'Ww;o')",
      "string:One Million and First" },
    { "format-integer(-5, 'Ww;o')", "string:-Fifth" },
    { "format-integer(2, 'W;o')", "string:SECOND" }
};

static const xp3EvalCase integerModifierCases[] = {
    { "format-integer(5, '1;')", "string:5" },
    { "format-integer(1, '001;')", "string:001" },
    { "format-integer(1, '1;c')", "string:1" },
    { "format-integer(1, '1;t')", "string:1" },
    { "format-integer(1, '1;a')", "string:1" },
    { "format-integer(1, '1;ot')", "string:1st" },
    { "format-integer(1, '1;o(-en)')", "string:1st" },
    { "format-integer(1, 'w;o(-e)')", "string:first" },
    { "format-integer(1, '1;c(x)t')", "string:1" },
    { "format-integer(1, '1;o(a)(b)a')", "string:1st" },
    { "format-integer(1, 'Ww;t')", "string:One" },
    { "format-integer(1234, '#;##1;')", "string:1;234" },
    /* The language: English for every one, without an error */
    { "format-integer(21, 'w', 'en')", "string:twenty one" },
    { "format-integer(21, 'w', 'EN-gb')", "string:twenty one" },
    { "format-integer(21, 'w', 'de')", "string:twenty one" },
    { "format-integer(21, 'w', ())", "string:twenty one" },
    { "format-integer(21, 'w', '')", "string:twenty one" },
    { "format-integer(11, 'Ww', '@*!+%')", "string:Eleven" },
    { "format-integer(2, '1;o', 'de')", "string:2nd" },
    { "format-integer(2, 'w;o', 'fr')", "string:second" }
};

/* FODF1310, for each kind of mistake */
static const xp3EvalCase integerErrorCases[] = {
    /* No primary format token */
    { "format-integer(5, '')", "error:FODF1310" },
    { "format-integer(5, ';')", "error:FODF1310" },
    { "format-integer(5, ';o')", "error:FODF1310" },
    /* Invalid decimal digit patterns */
    { "format-integer(5, '##0#')", "error:FODF1310" },
    { "format-integer(5, '0#')", "error:FODF1310" },
    { "format-integer(1500000, '11#0,000')", "error:FODF1310" },
    { "format-integer(5, '0,')", "error:FODF1310" },
    { "format-integer(5, ',0')", "error:FODF1310" },
    { "format-integer(5, '-1')", "error:FODF1310" },
    { "format-integer(5, '0,,0')", "error:FODF1310" },
    { "format-integer(5, '1a')", "error:FODF1310" },
    { "format-integer(-1, '1o')", "error:FODF1310" },
    { "format-integer(1234, '0a0')", "error:FODF1310" },
    { "format-integer(1234, '" AR1 "0')", "error:FODF1310" },
    { "format-integer(1234, '123" AR1 "')", "error:FODF1310" },
    /* Invalid format modifiers */
    { "format-integer(5, '1;x')", "error:FODF1310" },
    { "format-integer(1, '1;oo')", "error:FODF1310" },
    { "format-integer(1, '1;o(x')", "error:FODF1310" },
    { "format-integer(1, '1;o()')", "error:FODF1310" },
    { "format-integer(1, '1;o(-er)z')", "error:FODF1310" },
    { "format-integer(1234, 'Ww;o()(')", "error:FODF1310" },
    { "format-integer(1, 'w;o(a' || codepoints-to-string(10) || 'b)')",
      "error:FODF1310" },
    { "format-integer(1, 'w;at')", "error:FODF1310" }
};

static void
testFormatInteger(void) {
    CHECK_CASES(integerSpecCases);
    CHECK_CASES(integerDecimalCases);
    CHECK_CASES(integerSequenceCases);
    CHECK_CASES(integerWordCases);
    CHECK_CASES(integerModifierCases);
    CHECK_CASES(integerErrorCases);
}

/*
 * The date formatting functions (F&O 3.1, 9.8)
 */

/* The examples of 9.8.5 in English and the Gregorian calendar, with
 * $d, $t and $dt as 2002-12-31, 15:58:45.762+02:00 and both. Where the
 * spec shows PM, these are P.M., and [YWw] of 2002 is Two Thousand and
 * Two, where the table says Three. */
static const xp3EvalCase dateSpecCases[] = {
    { "format-date(xs:date('2002-12-31'), '[Y0001]-[M01]-[D01]')",
      "string:2002-12-31" },
    { "format-date(xs:date('2002-12-31'), '[M]-[D]-[Y]')",
      "string:12-31-2002" },
    { "format-date(xs:date('2002-12-31'), '[D]-[M]-[Y]')",
      "string:31-12-2002" },
    { "format-date(xs:date('2002-12-31'), '[D1] [MI] [Y]')",
      "string:31 XII 2002" },
    { "format-date(xs:date('2002-12-31'), '[D1o] [MNn], [Y]', 'en', (), "
      "())", "string:31st December, 2002" },
    { "format-date(xs:date('2002-12-31'), '[D01] [MN,*-3] [Y0001]', 'en', "
      "(), ())", "string:31 DEC 2002" },
    { "format-date(xs:date('2002-12-31'), '[MNn] [D], [Y]', 'en', (), ())",
      "string:December 31, 2002" },
    { "format-date(xs:date('2002-12-31'), '[[[Y0001]-[M01]-[D01]]]')",
      "string:[2002-12-31]" },
    { "format-date(xs:date('2002-12-31'), '[YWw]', 'en', (), ())",
      "string:Two Thousand and Two" },
    { "format-time(xs:time('15:58:45.762+02:00'), '[h]:[m01] [PN]', 'en', "
      "(), ())", "string:3:58 P.M." },
    { "format-time(xs:time('15:58:45.762+02:00'), '[h]:[m01]:[s01] [Pn]', "
      "'en', (), ())", "string:3:58:45 p.m." },
    { "format-time(xs:time('15:58:45.762+02:00'), '[H01]:[m01]')",
      "string:15:58" },
    { "format-time(xs:time('15:58:45.762+02:00'), "
      "'[H01]:[m01]:[s01].[f001]')", "string:15:58:45.762" },
    { "format-time(xs:time('15:58:45.762+02:00'), "
      "'[H01]:[m01]:[s01] [z,6-6]', 'en', (), ())",
      "string:15:58:45 GMT+02:00" },
    { "format-dateTime(xs:dateTime('2002-12-31T15:58:45.762+02:00'), "
      "'[h].[m01][Pn] on [FNn], [D1o] [MNn]')",
      "string:3.58p.m. on Tuesday, 31st December" },
    { "format-dateTime(xs:dateTime('2002-12-31T15:58:45.762+02:00'), "
      "'[M01]/[D01]/[Y0001] at [H01]:[m01]:[s01]')",
      "string:12/31/2002 at 15:58:45" },
    /* The empty sequence, whatever the picture */
    { "format-date((), '[Y]')", "" },
    { "format-date((), '[Q')", "" },
    { "format-time((), '[H]', 'en', (), ())", "" },
    { "format-dateTime((), '[bla]', 'xx', 'ZODIAC', ())", "" }
};

static const xp3EvalCase datePictureCases[] = {
    { FD(""), "string:" },
    { FD("[[Y]]"), "string:[Y]" },
    { FD("[[[Y]]]"), "string:[2026]" },
    { FD("a]]b"), "string:a]b" },
    { FD("[[a]]"), "string:[a]" },
    /* Whitespace in a marker is ignored */
    { FD("[ Y ]"), "string:2026" },
    { FD("[Y 0001]"), "string:2026" },
    { "format-date(xs:date('2026-03-05'), '[' || codepoints-to-string(10) "
      "|| 'Y0001 ]')", "string:2026" },
    { "format-date(xs:date('2012-05-18'), '[ D 01 ] [M 0 1] "
      "[ Y 0 0 0 1 ]')", "string:18 05 2012" },
    /* Second presentation modifiers, without a semicolon */
    { FD("[D1o]"), "string:5th" },
    { FD("[Dwo]"), "string:fifth" },
    { FD("[Dwt]"), "string:five" },
    { FD("[D1t]"), "string:5" },
    { FD("[D1c]"), "string:5" },
    { FD("[DWwo]"), "string:Fifth" },
    /* The last comma starts the width modifier */
    { "format-date(xs:date('2012-05-18'), '[Y9,999,*]')",
      "string:2,012" },
    { "format-date(xs:date('2012-05-18'), '[Y9,99-9,*]')",
      "string:2,01-2" },
    /* Unsupported tokens give the default */
    { FD("[Yx]"), "string:2026" },
    { FD("[Dn]"), "string:5" },
    { FD("[D#1]"), "string:5" },
    { FD("[D" AR1 "]"), "string:" AR5 }
};

static const xp3EvalCase dateYearCases[] = {
    { FD("[Y]"), "string:2026" },
    { FD("[Y1]"), "string:2026" },
    { FD("[Y,2]"), "string:2026" },
    { FD("[Y,5]"), "string:02026" },
    { FD("[Y,2-*]"), "string:2026" },
    { FD("[Y,*]"), "string:2026" },
    { FD("[Y,*-*]"), "string:2026" },
    /* Truncated to the maximum width, or to two or more digit signs */
    { FD("[Y01]"), "string:26" },
    { FD("[Y,2-2]"), "string:26" },
    { FD("[Y,*-2]"), "string:26" },
    { FD("[Y,1-3]"), "string:26" },
    { FD("[Y0001]"), "string:2026" },
    { "format-date(xs:date('0985-03-01'), '[Y,4-4]')", "string:0985" },
    { "format-date(xs:date('0985-03-01'), '[Y,2-5]')", "string:985" },
    { "format-date(xs:date('1200-01-01'), '[Y###9]')", "string:1200" },
    { "format-date(xs:date('0900-01-01'), '[Y###9]')", "string:900" },
    { "format-date(xs:date('654321-01-01'), '[Y#0,2-5]')",
      "string:54321" },
    { "format-date(xs:date('2016-01-01'), '[Y#.0]')", "string:1.6" },
    { "format-date(xs:date('2012-05-18'), '[Y9999,25]')",
      "string:0000000000000000000002012" },
    { "format-date(xs:date('2012-05-18'), '[Y" TH0 TH0 TH0 TH1 ",10]')",
      "string:" TH0 TH0 TH0 TH0 TH0 TH0 TH2 TH0 TH1 TH2 },
    { FDT("12345-03-15T13:07:09",
          "[Y] [Y,2] [Y01] [Y,2-2] [Y0001] [Y,4-4]"),
      "string:12345 12345 45 45 2345 2345" },
    { FDT("0987-03-15T13:07:09",
          "[Y] [Y,2] [Y01] [Y0001] [Y,*-4] [Y1,4]"),
      "string:987 987 87 0987 987 0987" },
    { FDT("2005-03-15T13:07:09", "[Y01] [Y,2-2] [Y1,2-2] [Y,1-1] [Y,3-3]"),
      "string:05 05 05 5 005" },
    /* Other numberings */
    { FD("[YI]"), "string:MMXXVI" },
    { FD("[Yw]"), "string:two thousand and twenty six" },
    { FD("[YWw]"), "string:Two Thousand and Twenty Six" },
    { FD("[Y1o]"), "string:2026th" },
    { FD("[Yi,3-3]"), "string:xxvi" },
    { "format-date(xs:date('2004-01-01'), '[Yi,3-3]')", "string:iv " },
    { "format-date(xs:date('1004-01-01'), '[Yi,4-4]')", "string:miv " },
    /* Negative years and year 0: the absolute value, and BC for the
     * era (D57) */
    { FDT("-0044-03-15T13:07:09", "[Y] [E] [Y0001] [YI] [Yw] [C]"),
      "string:44 BC 0044 XLIV forty four Gregorian" },
    { FDT("0000-03-15T13:07:09", "[Y] [E]"), "string:0 BC" },
    { FDT("0001-03-15T13:07:09", "[Y] [E] [C]"),
      "string:1 AD Gregorian" },
    { "format-date(xs:date('-0055-12-01'), '[Y][EN]', 'en', (), ())",
      "string:55BC" },
    { "format-date(xs:date('-2147483647-12-31'), '[Y]')",
      "string:2147483647" }
};

static const xp3EvalCase dateComponentCases[] = {
    { FD("[M]"), "string:3" },
    { FD("[M01]"), "string:03" },
    { FD("[M1,2]"), "string:03" },
    { FD("[M,4-4]"), "string:0003" },
    { FD("[M,*-2]"), "string:3" },
    { FD("[MI]"), "string:III" },
    { FD("[Mi]"), "string:iii" },
    { FD("[Mw]"), "string:three" },
    { FD("[Ma]"), "string:c" },
    { FD("[MA]"), "string:C" },
    { FD("[D]"), "string:5" },
    { FD("[D01]"), "string:05" },
    { FD("[D,3]"), "string:005" },
    { FD("[D,3-4]"), "string:005" },
    { FD("[D1,3]"), "string:005" },
    { FD("[D001]"), "string:005" },
    { FD("[D1o,3]"), "string:005th" },
    { FD("[d]"), "string:64" },
    { FD("[d001]"), "string:064" },
    { "format-date(xs:date('2016-02-01'), '[d]')", "string:32" },
    { "format-date(xs:date('2024-12-31'), '[d]')", "string:366" },
    { FD("[F1]"), "string:4" },
    { FD("[F0]"), "string:4" },
    { FD("[F01]"), "string:04" },
    { FD("[Fw]"), "string:four" },
    /* The time components */
    { FDT("2026-03-05T00:07:09.5", "[H]:[m]:[s]"), "string:0:07:09" },
    { FDT("2026-03-05T00:07:09.5", "[h]:[m]:[s] [P]"),
      "string:12:07:09 a.m." },
    { FDT("2026-03-05T12:07:09", "[h] [P]"), "string:12 p.m." },
    { FDT("2026-03-05T13:07:09", "[h01] [PN]"), "string:01 P.M." },
    { FDT("2026-03-05T13:07:09", "[Pn] [PNn] [P,1-1] [PN,1-1]"),
      "string:p.m. P.M. p P" },
    { FDT("2026-03-05T13:07:09", "[H1]:[m1]:[s1]"), "string:13:7:9" },
    { FDT("2026-03-05T03:07:09",
          "[H]/[H01]/[h]/[h01]/[m]/[m1]/[m01]/[s]/[s1]/[s01]"),
      "string:3/03/3/03/07/7/07/09/9/09" },
    { FDT("2026-03-05T03:07:09", "[Hw] [mw] [sw]"),
      "string:three seven nine" },
    { FT("24:00:00", "[H]:[m] [h] [P]"), "string:0:00 12 a.m." },
    { FT("09:15:06.456", "[H" AR0 "]:[m" AR0 "]:[s" AR0 AR0 "]"),
      "string:\xD9\xA9:" AR1 AR5 ":" AR0 "\xD9\xA6" },
    /* The era and the calendar */
    { FD("[E]"), "string:AD" },
    { FD("[EN]"), "string:AD" },
    { FD("[E1]"), "string:AD" },
    { FD("[C]"), "string:Gregorian" },
    { FD("[CN]"), "string:Gregorian" }
};

/* Names: by case, cut to the maximum width, abbreviated for days, and
 * padded to the minimum (D55) */
static const xp3EvalCase dateNameCases[] = {
    { FD("[MN]"), "string:MARCH" },
    { FD("[Mn]"), "string:march" },
    { FD("[MNn]"), "string:March" },
    { FD("[MNn,3-3]"), "string:Mar" },
    { FD("[MN,3-3]"), "string:MAR" },
    { FD("[MNn,*-4]"), "string:Marc" },
    { FD("[MNn,4-5]"), "string:March" },
    { FD("[MNn,10]"), "string:March     " },
    /* Plain cuts, where Saxon never goes below three letters */
    { FD("[MNn,1-2]"), "string:Ma" },
    { FD("[MNn,1-1]"), "string:M" },
    /* F is a name by default, in lower case as 9.8.4.1 says; Saxon
     * writes Thursday */
    { FD("[F]"), "string:thursday" },
    { FD("[FNn]"), "string:Thursday" },
    { FD("[FN]"), "string:THURSDAY" },
    { FD("[Fn]"), "string:thursday" },
    { FD("[Fx]"), "string:thursday" },
    { FD("[FNn,3-3]"), "string:Thu" },
    { FD("[FNn,2-2]"), "string:Th" },
    { FD("[FNn,*-1]"), "string:T" },
    { FD("[FNn,4-4]"), "string:Thur" },
    { FD("[FNn,5-5]"), "string:Thurs" },
    { FDT("2026-09-08T13:07:09",
          "[FNn,3-3] [FNn,4-4] [FNn,5-5] [FNn,2-2] [FNn,*-4] [FNn,*-5]"),
      "string:Tue Tues Tues  Tu Tues Tues" },
    { FDT("2026-09-09T13:07:09", "[FNn,4-4] [FNn,6-8] [FNn,10]"),
      "string:Weds Weds   Wednesday " },
    { FDT("2026-09-05T13:07:09",
          "[MNn,3-3] [FNn,3-3] [MNn,*-3] [FNn,*-3] [MN,*-3] [Mn,*-4]"),
      "string:Sep Sat Sep Sat SEP sept" },
    { FDT("2026-05-10T13:07:09", "[MNn,3-3] [MNn,10-12]|[MNn,12]|"),
      "string:May May       |May         |" },
    { FDT("2026-06-10T13:07:09", "[MNn,3-3] [MNn,*-3] [MNn,3-4]"),
      "string:Jun Jun June" },
    /* Names for components without names give the default */
    { FD("[YN]"), "string:2026" },
    { FD("[dNn]"), "string:64" }
};

/* Weeks: ISO weeks of the year, and weeks of the month by the
 * Thursday of each week (9.8.4.8), also in the AD calendar */
static const xp3EvalCase dateWeekCases[] = {
    { FD("[W]"), "string:10" },
    { FD("[W01]"), "string:10" },
    { FD("[w]"), "string:1" },
    { FDT("2026-01-01T00:00:00", "[W] [w] [d] [F1] [FNn]"),
      "string:1 1 1 4 Thursday" },
    { FDT("2027-01-01T00:00:00", "[W] [w] [d] [F1]"), "string:53 5 1 5" },
    { FDT("2026-12-31T00:00:00", "[W] [w] [d] [F1]"),
      "string:53 5 365 4" },
    { FDT("2026-03-01T00:00:00", "[W] [w] [F1]"), "string:9 4 7" },
    { FDT("2026-03-02T00:00:00", "[W] [w] [F1]"), "string:10 1 1" },
    { FDT("2026-06-07T00:00:00", "[w] [F1] [F0]"), "string:1 7 7" },
    { FDT("2026-06-01T00:00:00", "[w]"), "string:1" },
    { FDT("2026-02-01T00:00:00", "[w]"), "string:5" },
    /* The examples of 9.8.4.8 */
    { "format-date(xs:date('2013-01-29'), '[w]')", "string:5" },
    { "format-date(xs:date('2013-02-01'), '[w]')", "string:5" },
    /* A week whose Thursday is in the next month or year belongs
     * there; Saxon and QT3 format-date-011 keep it in its own month */
    { FDT("2026-08-31T00:00:00", "[w]"), "string:1" },
    { FDT("2026-03-31T00:00:00", "[W] [w] [F1]"), "string:14 1 2" },
    { FDT("2024-12-30T00:00:00", "[W] [w] [d] [F1]"),
      "string:1 1 365 1" },
    { "format-date(xs:date('2006-01-30'), '[w]', (), 'ISO', ())",
      "string:1" },
    { "format-date(xs:date('2005-12-31'), '[w]', (), 'ISO', ())",
      "string:5" },
    { "format-date(xs:date('2005-01-01'), '[W]', (), 'ISO', ())",
      "string:53" },
    { "format-date(xs:date('2008-04-01'), '[W] [F01]', (), 'Q{}ISO', ())",
      "string:14 02" }
};

/* Fractional seconds (9.8.4.5), truncated, from nanoseconds */
static const xp3EvalCase dateFractionCases[] = {
    { FDT("2026-03-05T13:07:09.123456789", "[f]"), "string:123456789" },
    { FDT("2026-03-05T13:07:09.123456789", "[f1]"), "string:123456789" },
    { FDT("2026-03-05T13:07:09.123456789", "[f01]"), "string:12" },
    { FDT("2026-03-05T13:07:09.123456789", "[f001]"), "string:123" },
    { FDT("2026-03-05T13:07:09.123456789", "[f,3]"),
      "string:123456789" },
    { FDT("2026-03-05T13:07:09.123456789", "[f,3-3]"), "string:123" },
    { FDT("2026-03-05T13:07:09.123456789", "[f,1-6]"), "string:123456" },
    { FDT("2026-03-05T13:07:09.123456789", "[f,*-2]"), "string:12" },
    { FDT("2026-03-05T13:07:09.123456789", "[f000000000000]"),
      "string:123456789000" },
    { FDT("2026-03-05T13:07:09.123456789", "[f1,2-4]"), "string:1234" },
    { FDT("2026-03-05T13:07:09.123456789", "[f001,2-4]"), "string:1234" },
    { FDT("2026-03-05T13:07:09.123456789", "[f#]"), "string:123456789" },
    /* Three digit signs give three digits; Saxon gives six */
    { FDT("2026-03-05T13:07:09.123456789", "[f0##]"), "string:123" },
    { FDT("2026-03-05T13:07:09.5", "[f]"), "string:5" },
    { FDT("2026-03-05T13:07:09.5", "[f001]"), "string:500" },
    { FDT("2026-03-05T13:07:09.5", "[f,3]"), "string:500" },
    { FDT("2026-03-05T13:07:09.5", "[f,1-3]"), "string:5" },
    { FDT("2026-03-05T13:07:09.5", "[f,2-3]"), "string:50" },
    { FDT("2026-03-05T13:07:09", "[f]"), "string:0" },
    { FDT("2026-03-05T13:07:09", "[f,2]"), "string:00" },
    { FDT("2026-03-05T13:07:09.999", "[s].[f01]"), "string:09.99" },
    { FDT("2026-03-05T13:07:09.999999999", "[s].[f001]"),
      "string:09.999" },
    { FDT("2026-03-05T13:07:09.05", "[f1]"), "string:05" },
    { FDT("2026-03-05T13:07:09.123", "[f1o]"), "string:123" },
    { FDT("2026-03-05T13:07:09.123", "[fw]"), "string:123" },
    { FT("12:01:01.006", "[f,*-2]"), "string:0" },
    { FT("12:01:01.006", "[f,4-4]"), "string:0060" },
    { FT("12:01:01.123", "[f99#]"), "string:123" },
    { FT("12:01:01.12", "[f777]"), "string:120" },
    { FT("12:01:01.123", "[f111,2-2]"), "string:123" },
    { FT("12:01:01.135", "[f0''0''0]"), "string:1'3'5" },
    { FT("12:01:01.135", "[f00''0]"), "string:13'5" },
    { FT("12:01:01.135", "[f,6-*]"), "string:135000" },
    { FT("12:01:01.123", "[f" AR0 "~" AR0 "~" AR0 "]"),
      "string:" AR1 "~" AR2 "~" AR3 },
    { FT("12:01:01.1", "[f1###,3-3]"), "string:100" }
};

/* Timezones (9.8.4.6): the table of examples, at 12:00:00 with -10:00,
 * -05:00, +00:00, +05:30 and +13:00 */
#define ZONES(picture) \
    "string-join(('-10:00', '-05:00', 'Z', '+05:30', '+13:00') ! " \
    "format-time(xs:time('12:00:00' || .), '" picture "'), ' ')"

static const xp3EvalCase dateTimezoneCases[] = {
    { ZONES("[Z]"), "string:-10:00 -05:00 +00:00 +05:30 +13:00" },
    { ZONES("[Z0]"), "string:-10 -5 +0 +5:30 +13" },
    { ZONES("[Z0:00]"), "string:-10:00 -5:00 +0:00 +5:30 +13:00" },
    { ZONES("[Z00:00]"), "string:-10:00 -05:00 +00:00 +05:30 +13:00" },
    { ZONES("[Z0000]"), "string:-1000 -0500 +0000 +0530 +1300" },
    { ZONES("[Z00:00t]"), "string:-10:00 -05:00 Z +05:30 +13:00" },
    { ZONES("[z]"),
      "string:GMT-10:00 GMT-05:00 GMT+00:00 GMT+05:30 GMT+13:00" },
    { ZONES("[ZZ]"), "string:W R Z +05:30 +13:00" },
    /* Without a place, names are the offsets (D52) */
    { ZONES("[ZN]"), "string:-10:00 -05:00 +00:00 +05:30 +13:00" },
    { ZONES("[Z00]"), "string:-10 -05 +00 +05:30 +13" },
    { ZONES("[Z000]"), "string:-1000 -500 +000 +530 +1300" },
    { ZONES("[Z0t]"), "string:-10 -5 Z +5:30 +13" },
    { ZONES("[z0]"), "string:GMT-10 GMT-5 GMT+0 GMT+5:30 GMT+13" },
    { ZONES("[Z" AR1 "]"),
      "string:-" AR1 AR0 " -" AR5 " +" AR0 " +" AR5 ":" AR3 AR0
      " +" AR1 AR3 },
    { ZONES("[Z" OS1 ":" OS0 OS1 "]"),
      "string:-" OS1 OS0 ":" OS0 OS0 " -" "\xF0\x90\x92\xA5" ":" OS0 OS0
      " +" OS0 ":" OS0 OS0 " +" "\xF0\x90\x92\xA5" ":" OS3 OS0
      " +" OS1 OS3 ":" OS0 OS0 },
    { ZONES("[z00~00]"),
      "string:GMT-10~00 GMT-05~00 GMT+00~00 GMT+05~30 GMT+13~00" },
    /* A single character is the first presentation modifier, so [Zt]
     * is the default; Saxon writes Z for UTC */
    { FT("12:00:00Z", "[Zt]"), "string:+00:00" },
    { FT("12:00:00-00:30", "[Z] [Z0]"), "string:-00:30 -0:30" },
    { FT("12:00:00+14:00", "[ZZ] [Z0000]"), "string:+14:00 +1400" },
    { FT("12:00:00-12:00", "[ZZ]"), "string:Y" },
    { FT("12:00:00+12:00", "[ZZ]"), "string:M" },
    { FT("12:00:00+10:00", "[ZZ] [Z0]"), "string:K +10" },
    { FT("12:00:00+09:00", "[ZZ]"), "string:I" },
    { FT("12:00:00-01:00", "[ZZ]"), "string:N" },
    { FD("[Z00000]"), "string:+0100" },
    { FD("[Z01:01]"), "string:+01:00" },
    { FD("[Z0.00]"), "string:+1.00" },
    { FD("[Z,2]"), "string:+01:00" },
    { FD("[Z,8]"), "string:+01:00  " },
    { FD("[zZ]"), "string:A" },
    { FD("[Zx]"), "string:+01:00" },
    /* Values without a timezone: nothing, but J for [ZZ] */
    { FDT("2026-03-05T13:07:09", "[Z]"), "string:" },
    { FDT("2026-03-05T13:07:09", "[z]"), "string:" },
    { FDT("2026-03-05T13:07:09", "[ZZ]"), "string:J" },
    { FDT("2026-03-05T13:07:09", "[ZN]"), "string:" },
    { FDT("2026-03-05T13:07:09", "[Z0,6]|"), "string:|" },
    { "format-date(xs:date('1987-12-13'), '[ZZ]')", "string:J" }
};

/* The language, the calendar and the place (9.8.4.8, D52) */
static const xp3EvalCase dateArgumentCases[] = {
    { FD5("[D] [MNn] [Y]", "(), (), ()"), "string:5 March 2026" },
    { FD5("[D] [MNn] [Y]", "'en', (), ()"), "string:5 March 2026" },
    { FD5("[D] [MNn] [Y]", "'en-GB', (), ()"), "string:5 March 2026" },
    /* Language tags ignore case; Saxon writes the prefix for EN */
    { FD5("[D] [MNn] [Y]", "'EN', (), ()"), "string:5 March 2026" },
    { FD5("[D] [MNn] [Y]", "'de', (), ()"),
      "string:[Language: en]5 March 2026" },
    { FD5("[D] [MNn] [Y]", "'xx', (), ()"),
      "string:[Language: en]5 March 2026" },
    { FD5("[D] [MNn] [Y]", "'', (), ()"),
      "string:[Language: en]5 March 2026" },
    { FD5("[D] [MNn] [Y]", "'not a lang', (), ()"),
      "string:[Language: en]5 March 2026" },
    { FD5("[D] [M] [Y]", "'english', (), ()"),
      "string:[Language: en]5 3 2026" },
    { FD5("[Dw]", "'de', (), ()"), "string:[Language: en]five" },
    { FD5("[D] [MNn] [Y]", "(), 'AD', ()"), "string:5 March 2026" },
    { FD5("[D] [MNn] [Y]", "(), 'ISO', ()"), "string:5 March 2026" },
    { FD5("[D] [MNn] [Y]", "(), ' AD ', ()"), "string:5 March 2026" },
    { FD5("[D] [MNn] [Y]", "(), 'Q{}AD', ()"), "string:5 March 2026" },
    { FD5("[D] [MNn] [Y]", "(), 'CE', ()"),
      "string:[Calendar: AD]5 March 2026" },
    { FD5("[D] [MNn] [Y]", "(), 'AH', ()"),
      "string:[Calendar: AD]5 March 2026" },
    { FD5("[D] [MNn] [Y]", "(), 'OS', ()"),
      "string:[Calendar: AD]5 March 2026" },
    { FD5("[D] [MNn] [Y]", "(), 'Q{http://example.com/}cal', ()"),
      "string:[Calendar: AD]5 March 2026" },
    { FD5("[D] [MNn] [Y]", "(), 'xs:cal', ()"),
      "string:[Calendar: AD]5 March 2026" },
    { FD5("[D] [Y]", "'xx', 'AH', ()"),
      "string:[Calendar: AD][Language: en]5 2026" },
    /* The ISO calendar: the era is a minus sign or nothing (9.8.4.8);
     * Saxon writes AD */
    { FD5("[W] [w] [F1] [E]|", "(), 'ISO', ()"), "string:10 1 4 |" },
    { FD5("[W] [w] [F1] [E] [C]", "(), 'AD', ()"),
      "string:10 1 4 AD Gregorian" },
    { "format-date(xs:date('-0044-03-15'), '[E][Y]', (), 'ISO', ())",
      "string:-44" },
    { "format-date(xs:date('2026-03-05'), '[C]', (), 'ISO', ())",
      "string:ISO" },
    /* The place changes nothing without a timezone database */
    { FD5("[D] [MNn] [Y] [Z] [ZN]", "(), (), 'us'"),
      "string:5 March 2026 +01:00 +01:00" },
    { FD5("[D] [MNn] [Y] [Z] [ZN]", "(), (), 'America/New_York'"),
      "string:5 March 2026 +01:00 +01:00" },
    { FD5("[D] [MNn] [Y] [Z]", "(), (), 'Nowhere/Land'"),
      "string:5 March 2026 +01:00" },
    { "format-dateTime(xs:dateTime('2026-07-05T12:00:00Z'), "
      "'[H01]:[m01] [Z] [ZN] [z]', (), (), 'America/New_York')",
      "string:12:00 +00:00 +00:00 GMT+00:00" },
    { "format-time(xs:time('09:05:03.25+01:00'), "
      "'[H01]:[m01]:[s01].[f001] [Z] [P]', 'en', (), 'de')",
      "string:09:05:03.250 +01:00 a.m." }
};

/* FOFD1340 and FOFD1350, each for several reasons */
static const xp3EvalCase dateErrorCases[] = {
    /* Brackets */
    { FD("]"), "error:FOFD1340" },
    { FD("a]b"), "error:FOFD1340" },
    { FD("["), "error:FOFD1340" },
    { FD("[Y"), "error:FOFD1340" },
    /* Markers */
    { FD("[]"), "error:FOFD1340" },
    { FD("[ ]"), "error:FOFD1340" },
    { FD("[Q]"), "error:FOFD1340" },
    { FD("[yY]"), "error:FOFD1340" },
    { FD("[bla]"), "error:FOFD1340" },
    /* Widths */
    { FD("[Y,]"), "error:FOFD1340" },
    { FD("[Y,0]"), "error:FOFD1340" },
    { FD("[Y,2-1]"), "error:FOFD1340" },
    { FD("[Y,x]"), "error:FOFD1340" },
    { FD("[Y,-2]"), "error:FOFD1340" },
    { FD("[Y,2-]"), "error:FOFD1340" },
    { FD("[Y,2-0]"), "error:FOFD1340" },
    { "format-date(xs:date('2016-01-01'), '[Y#.0,4-3]')", "error:FOFD1340" },
    { FD("[Y,99999999999999999999999-99999999999999999999998]"),
      "error:FOFD1340" },
    /* Decimal digit patterns: in a date picture, FOFD1340 */
    { FD("[Y#,##0]"), "error:FOFD1340" },
    { FD("[Y0,000]"), "error:FOFD1340" },
    { FD("[Y999#]"), "error:FOFD1340" },
    /* A semicolon in the presentation modifier, as fn:format-integer
     * writes its format modifier, is an error in a date picture; in a
     * decimal digit pattern it is a grouping separator (QT3
     * format-date-029), and the pattern 1; is invalid */
    { FD("[Y1;o]"), "error:FOFD1340" },
    { FD("[D1;o]"), "error:FOFD1340" },
    { FD("[D1;c]"), "error:FOFD1340" },
    { FD("[Dw;o]"), "error:FOFD1340" },
    { FD("[DWw;o]"), "error:FOFD1340" },
    { FD("[Y;o]"), "error:FOFD1340" },
    { FT("12:00:05", "[sw;o]"), "error:FOFD1340" },
    { "format-date(xs:date('2012-05-18'), '[Y9;999]')", "string:2;012" },
    { FD("[D;]"), "error:FOFD1340" },
    { FT("12:00:00", "[H9#]"), "error:FOFD1340" },
    { FT("12:01:01.123", "[f#99]"), "error:FOFD1340" },
    { FT("12:01:01.123", "[f#9" AR0 "]"), "error:FOFD1340" },
    { FT("12:01:01.123", "[f1,0-3]"), "error:FOFD1340" },
    { FD("[Z0#]"), "error:FOFD1340" },
    /* Calendars */
    { FD5("[D]", "(), 'XX', ()"), "error:FOFD1340" },
    { FD5("[D]", "(), 'ad', ()"), "error:FOFD1340" },
    { FD5("[D]", "(), '', ()"), "error:FOFD1340" },
    { FD5("[D]", "(), 'p:cal', ()"), "error:FOFD1340" },
    { FD5("[D]", "(), '1bad', ()"), "error:FOFD1340" },
    { FD5("[D]", "(), ':w', ()"), "error:FOFD1340" },
    { FD5("[D]", "(), 'Q{}ZODIAC', ()"), "error:FOFD1340" },
    { FD5("[D]", "(), 'Q{}1', ()"), "error:FOFD1340" },
    { FD5("[D]", "(), 'Q{a{b}c', ()"), "error:FOFD1340" },
    /* Components a value doesn't have */
    { FD("[H]"), "error:FOFD1350" },
    { FD("[h]"), "error:FOFD1350" },
    { FD("[m]"), "error:FOFD1350" },
    { FD("[s]"), "error:FOFD1350" },
    { FD("[f]"), "error:FOFD1350" },
    { FD("[P]"), "error:FOFD1350" },
    { FT("09:05:03", "[Y]"), "error:FOFD1350" },
    { FT("09:05:03", "[D]"), "error:FOFD1350" },
    { FT("09:05:03", "[F]"), "error:FOFD1350" },
    { FT("09:05:03", "[W]"), "error:FOFD1350" },
    { FT("09:05:03", "[E]"), "error:FOFD1350" },
    /* Saxon writes Gregorian */
    { FT("09:05:03", "[C]"), "error:FOFD1350" },
    /* A minimum width past the string limit, before allocating */
    { FD("[Y,3000000000]"), "error:XPDY0130" },
    { FD("[MNn,99999999999999999999]"), "error:XPDY0130" },
    /* The types of the arguments */
    { "format-date('2026-03-05', '[Y]')", "error:XPTY0004" },
    { "format-date(xs:date('2026-03-05'), '[Y]', 'en', (), 5)",
      "error:XPTY0004" }
};

static void
testFormatDate(void) {
    CHECK_CASES(dateSpecCases);
    CHECK_CASES(datePictureCases);
    CHECK_CASES(dateYearCases);
    CHECK_CASES(dateComponentCases);
    CHECK_CASES(dateNameCases);
    CHECK_CASES(dateWeekCases);
    CHECK_CASES(dateFractionCases);
    CHECK_CASES(dateTimezoneCases);
    CHECK_CASES(dateArgumentCases);
    CHECK_CASES(dateErrorCases);
}

/* A large width works within the limit */
static void
testLargeWidth(void) {
    checkEval("string-length(" FD("[Y,100000]") ")", "integer:100000");
    checkEval("string-length(" FD("[MNn,100000]") ")", "integer:100000");
    checkEval("ends-with(" FD("[Y,100000]") ", '002026')", "boolean:true");
}

/*
 * Levels and folding
 */

static void
testLevels(void) {
    xp3StaticContext *ctx = xp3NewStaticContext();
    char actual[256];

    if ((ctx == NULL) ||
        (xp3SetStaticContextLanguageLevel(ctx, XP3_XPATH_20) < 0)) {
        check(0, "context created");
        xp3FreeStaticContext(ctx);
        return;
    }
    run(ctx, dynamic, "format-integer(1, '1')", actual, sizeof(actual));
    check(strcmp(actual, "error:XPST0017") == 0,
          "fn:format-integer is not in XPath 2.0");
    run(ctx, dynamic, FD("[Y]"), actual, sizeof(actual));
    check(strcmp(actual, "error:XPST0017") == 0,
          "neither is fn:format-date");
    xp3SetStaticContextLanguageLevel(ctx, XP3_XPATH_30);
    run(ctx, dynamic, "format-integer(1, 'w') || " FD("[Y]"), actual,
        sizeof(actual));
    check(strcmp(actual, "string:one2026") == 0, "both are in XPath 3.0");
    xp3FreeStaticContext(ctx);
}

/* Whether an expression compiles to a constant */
static int
isFolded(const char *expr) {
    xp3Expr *compiled = xp3Compile(NULL, BAD_CAST expr, NULL);
    int folded;

    if (compiled == NULL) {
        xp3TestFail("%s doesn't compile", expr);
        return(-1);
    }
    folded = (compiled->ast->root->kind == XP3_AST_CONSTANT);
    xp3FreeExpr(compiled);
    return(folded);
}

/*
 * The generated properties decide: fn:format-integer#3 is
 * context-independent and folds; #2 and the date functions depend on
 * defaults of the dynamic context and don't
 */
static void
testFolding(void) {
    check(isFolded("format-integer(21, 'w', 'en')") == 1,
          "format-integer#3 is folded");
    check(isFolded("format-integer(21, 'w')") == 0,
          "format-integer#2 is not");
    check(isFolded(FD("[Y]")) == 0, "nor format-date#2");
    check(isFolded(FD5("[Y]", "(), (), ()")) == 0, "nor format-date#5");
    check(isFolded("format-integer(1, '', 'en')") == 0,
          "an error stays for the evaluation");
}

/*
 * Prefixes of calendar names are resolved with the statically known
 * namespaces, which the expression keeps
 */
static void
testCalendarNamespaces(void) {
    xp3StaticContext *ctx = xp3NewStaticContext();
    xp3Expr *compiled;
    char actual[256];

    if ((ctx == NULL) || (xp3DeclareNamespace(ctx, BAD_CAST "cal",
                                              BAD_CAST "urn:cal") < 0)) {
        check(0, "context created");
        xp3FreeStaticContext(ctx);
        return;
    }
    run(ctx, dynamic, FD5("[Y]", "(), 'cal:x', ()"), actual,
        sizeof(actual));
    check(strcmp(actual, "string:[Calendar: AD]2026") == 0,
          "a declared prefix is resolved");
    run(ctx, dynamic, FD5("[Y]", "(), 'other:x', ()"), actual,
        sizeof(actual));
    check(strcmp(actual, "error:FOFD1340") == 0,
          "an undeclared prefix is FOFD1340");

    compiled = xp3Compile(ctx, BAD_CAST FD5("[Y]", "(), (), ()"), NULL);
    check((compiled != NULL) && (compiled->namespaces != NULL),
          "format-date#5 keeps the namespaces");
    xp3FreeExpr(compiled);
    compiled = xp3Compile(ctx, BAD_CAST FD("[Y]"), NULL);
    check((compiled != NULL) && (compiled->namespaces == NULL),
          "format-date#2 doesn't need them");
    xp3FreeExpr(compiled);
    xp3FreeStaticContext(ctx);
}

/*
 * Random decimal digit patterns: removing the grouping separators and
 * the leading zeros from the result and mapping the digits to ASCII
 * gives the integer back
 */

/* xorshift64, for repeatable random tests */
static uint64_t rngState = UINT64_C(0x9E3779B97F4A7C15);

static uint64_t
rng(void) {
    rngState ^= rngState << 13;
    rngState ^= rngState >> 7;
    rngState ^= rngState << 17;
    return(rngState);
}

static int
randomBelow(int limit) {
    return((int) (rng() % (uint64_t) limit));
}

/* Zeros of digit families: ASCII, Arabic-Indic, Thai, Osmanya and
 * mathematical bold */
static const int propertyZeros[] = { '0', 0x0660, 0x0E50, 0x104A0, 0x1D7CE };

/* Grouping separators: none is a digit or a quote */
static const int propertySeparators[] = {
    ',', '.', ' ', '-', '/', 0x00B7, 0x066C, 0x2009
};

/* Append a code point as UTF-8 */
static void
appendChar(char *out, size_t size, int c) {
    xmlChar encoded[5];
    int len = xp3EncodeChar(c, encoded);
    size_t used = strlen(out);

    encoded[len] = 0;
    snprintf(out + used, size - used, "%s", (const char *) encoded);
}

/* A random valid pattern; *mandatory is set to its mandatory digits */
static void
randomPattern(char *out, size_t size, int *zero, int *mandatory) {
    int optional = randomBelow(4);
    int i;

    *zero = propertyZeros[randomBelow(5)];
    *mandatory = 1 + randomBelow(6);
    out[0] = 0;
    for (i = 0; i < optional + *mandatory; i++) {
        if ((i > 0) && (randomBelow(3) == 0))
            appendChar(out, size, propertySeparators[randomBelow(8)]);
        if (i < optional)
            appendChar(out, size, '#');
        else
            appendChar(out, size, *zero + randomBelow(10));
    }
}

/* A random integer of 1 to 40 digits, maybe negative */
static void
randomInteger(char *out, size_t size) {
    int len = 1 + randomBelow(40);
    int i;

    out[0] = 0;
    if (randomBelow(4) == 0)
        appendChar(out, size, '-');
    appendChar(out, size, '1' + randomBelow(9));
    for (i = 1; i < len; i++)
        appendChar(out, size, '0' + randomBelow(10));
    if (randomBelow(20) == 0)
        snprintf(out, size, "0");
}

/*
 * Read a formatted number back: an optional minus sign, then digits
 * of the family with anything else skipped as a separator, without
 * leading zeros. Returns the number of digits read, or -1 if a digit
 * is from another family.
 */
static int
readBack(const char *result, int zero, char *out, size_t size) {
    size_t len = strlen(result);
    size_t pos = 0;
    int digits = 0;
    int c;

    out[0] = 0;
    if ((len > 0) && (result[0] == '-')) {
        appendChar(out, size, '-');
        pos++;
    }
    while (pos < len) {
        int digitZero;
        int value;

        c = xp3NextChar(BAD_CAST result, len, &pos);
        value = xp3UnicodeDigitValue(c, &digitZero);
        if (value < 0)
            continue;
        if (digitZero != zero)
            return(-1);
        digits++;
        /* Leading zeros are padding */
        if ((value == 0) && ((out[0] == 0) ||
                             ((out[0] == '-') && (out[1] == 0))))
            continue;
        appendChar(out, size, '0' + value);
    }
    if ((out[0] == 0) || ((out[0] == '-') && (out[1] == 0)))
        snprintf(out, size, "0");
    return(digits);
}

static void
testRandomPatterns(void) {
    int failures = 0;
    int i;

    for (i = 0; i < 1000; i++) {
        char pattern[256];
        char number[64];
        char expr[512];
        char actual[1024];
        char back[128];
        int zero;
        int mandatory;
        int digits;

        randomPattern(pattern, sizeof(pattern), &zero, &mandatory);
        randomInteger(number, sizeof(number));
        snprintf(expr, sizeof(expr), "format-integer(%s, '%s')", number,
                 pattern);
        run(optimized, dynamic, expr, actual, sizeof(actual));
        if (strncmp(actual, "string:", 7) != 0) {
            xp3TestFail("%s gave %s", expr, actual);
            failures++;
        } else {
            digits = readBack(actual + 7, zero, back, sizeof(back));
            if ((digits < mandatory) || (strcmp(back, number) != 0)) {
                xp3TestFail("%s gave %s, read back as %s", expr, actual + 7,
                            back);
                failures++;
            }
        }
        if (failures > 5)
            break;
    }
    check(failures == 0, "random patterns give their integers back");
}

/*
 * fn:format-number (F&O 3.1, 4.7)
 */

#define FORMATS_NS "http://example.com/formats"

/* Settings of the formats the tests declare */
static const xp3DecimalFormatSetting chSettings[] = {
    /* The example of 4.7.2 */
    { XP3_DECIMAL_FORMAT_GROUPING_SEPARATOR, BAD_CAST PRIME },
    { XP3_DECIMAL_FORMAT_DECIMAL_SEPARATOR, BAD_CAST MIDDOT }
};
static const xp3DecimalFormatSetting fortranSettings[] = {
    { XP3_DECIMAL_FORMAT_EXPONENT_SEPARATOR, BAD_CAST "E" }
};
/* The three custom formats of the Saxon probes */
static const xp3DecimalFormatSetting deSettings[] = {
    { XP3_DECIMAL_FORMAT_DECIMAL_SEPARATOR, BAD_CAST "," },
    { XP3_DECIMAL_FORMAT_GROUPING_SEPARATOR, BAD_CAST "." }
};
static const xp3DecimalFormatSetting swissSettings[] = {
    { XP3_DECIMAL_FORMAT_GROUPING_SEPARATOR, BAD_CAST "'" },
    { XP3_DECIMAL_FORMAT_MINUS_SIGN, BAD_CAST MINUS },
    { XP3_DECIMAL_FORMAT_INFINITY, BAD_CAST "unendlich" },
    { XP3_DECIMAL_FORMAT_NAN, BAD_CAST "keine Zahl" }
};
static const xp3DecimalFormatSetting altSettings[] = {
    { XP3_DECIMAL_FORMAT_ZERO_DIGIT, BAD_CAST AR0 },
    { XP3_DECIMAL_FORMAT_DIGIT, BAD_CAST "@" },
    { XP3_DECIMAL_FORMAT_PATTERN_SEPARATOR, BAD_CAST "|" },
    { XP3_DECIMAL_FORMAT_PERCENT, BAD_CAST "p" },
    { XP3_DECIMAL_FORMAT_PER_MILLE, BAD_CAST "m" },
    { XP3_DECIMAL_FORMAT_EXPONENT_SEPARATOR, BAD_CAST "E" }
};
static const xp3DecimalFormatSetting wideSettings[] = {
    { XP3_DECIMAL_FORMAT_PERCENT, BAD_CAST SMILE },
    { XP3_DECIMAL_FORMAT_EXPONENT_SEPARATOR, BAD_CAST "x" }
};
/* Digits, grouping and decimal separator outside the BMP */
static const xp3DecimalFormatSetting osmanyaSettings[] = {
    { XP3_DECIMAL_FORMAT_ZERO_DIGIT, BAD_CAST OS0 },
    { XP3_DECIMAL_FORMAT_GROUPING_SEPARATOR, BAD_CAST AEGEAN },
    { XP3_DECIMAL_FORMAT_DECIMAL_SEPARATOR, BAD_CAST SMILE }
};

#define SETTINGS(settings) settings, sizeof(settings) / sizeof((settings)[0])

/* Declare the formats of the tests and the prefix f. Returns 0 or -1. */
static int
declareFormats(xp3StaticContext *ctx) {
    if ((xp3DeclareNamespace(ctx, BAD_CAST "f", BAD_CAST FORMATS_NS) < 0) ||
        (xp3DeclareDecimalFormat(ctx, NULL, BAD_CAST "ch",
                                 SETTINGS(chSettings)) < 0) ||
        (xp3DeclareDecimalFormat(ctx, NULL, BAD_CAST "fortran",
                                 SETTINGS(fortranSettings)) < 0) ||
        (xp3DeclareDecimalFormat(ctx, NULL, BAD_CAST "de",
                                 SETTINGS(deSettings)) < 0) ||
        (xp3DeclareDecimalFormat(ctx, BAD_CAST FORMATS_NS, BAD_CAST "ch",
                                 SETTINGS(swissSettings)) < 0) ||
        (xp3DeclareDecimalFormat(ctx, NULL, BAD_CAST "alt",
                                 SETTINGS(altSettings)) < 0) ||
        (xp3DeclareDecimalFormat(ctx, NULL, BAD_CAST "wide",
                                 SETTINGS(wideSettings)) < 0) ||
        (xp3DeclareDecimalFormat(ctx, NULL, BAD_CAST "osmanya",
                                 SETTINGS(osmanyaSettings)) < 0))
        return(-1);
    return(0);
}

static const xp3EvalCase numberSpecCases[] = {
    /* The examples of 4.7.2 */
    { "format-number(12345.6, '#,###.00')", "string:12,345.60" },
    { "format-number(12345678.9, '9,999.99')", "string:12,345,678.90" },
    { "format-number(123.9, '9999')", "string:0124" },
    { "format-number(0.14, '01%')", "string:14%" },
    { "format-number(-6, '000')", "string:-006" },
    { "format-number(1234.5678, '#" PRIME "##0" MIDDOT "00', 'ch')",
      "string:1" PRIME "234" MIDDOT "57" },
    { "format-number(1234.5678, '00.000E0', 'fortran')",
      "string:12.346E2" },
    { "format-number(0.234, '0.0E0', 'fortran')", "string:2.3E-1" },
    { "format-number(0.234, '#.00E0', 'fortran')", "string:0.23E0" },
    { "format-number(0.234, '.00E0', 'fortran')", "string:.23E0" },
    /* The examples of F&O 3.0, 4.7.2, which had exponents before its
     * rules did */
    { "format-number(12.34, '0.000e00')", "string:1.234e01" },
    { "format-number(12.34, '#.000e0')", "string:0.123e2" },
    /* The notes of 4.7.4 */
    { "format-number(0.123, '#.e9')", "string:0.1e0" },
    { "format-number(0.23, '#')", "string:0" },
    { "format-number(0.1, '.9e9')", "string:.1e0" },
    { "format-number(0.1, '#.9e9')", "string:0.1e0" },
    /* The empty sequence is NaN, and the format is still checked */
    { "format-number((), '0')", "string:NaN" },
    { "format-number((), '0.00;(0.00)')", "string:NaN" },
    { "format-number((), 'x')", "error:FODF1310" },
    { "format-number(1234.5, '#,##0.00', ())", "string:1,234.50" }
};

/* From QT3 fn-format-number, where the rules leave room or where they
 * changed from 3.0 */
static const xp3EvalCase numberQt3Cases[] = {
    { "format-number(2392.14*36.58, '000,000.000000')",
      "string:087,504.481200" },
    { "format-number(2392.14*(-36.58), '000,000.000###;###,###.000###')",
      "string:87,504.4812" },
    { "format-number(0.4857, '###.###" PER_MILLE "')",
      "string:485.7" PER_MILLE },
    { "format-number(2.14*86.58, 'PREFIX##00.000###SUFFIX')",
      "string:PREFIX185.2812SUFFIX" },
    /* A grouping separator every two digits, from the picture */
    { "format-number(123456789012345678901234567890123456789012345678900000,"
      " '#,#0.0')",
      "string:12,34,56,78,90,12,34,56,78,90,12,34,56,78,90,12,34,56,78,90,"
      "12,34,56,78,90,00,00.0" },
    { "format-number(1234e0, '0000.####') || '|' || "
      "format-number(1234.00, '0000.####')", "string:1234|1234" },
    { "format-number(1234567890.123456, '000.000')",
      "string:1234567890.123" },
    { "format-number(12.34, '9,999.99')", "string:0,012.34" },
    { "format-number(0, '#') || format-number(0.0, '#') || "
      "format-number(0.0e0, '#') || format-number(xs:float(0), '#')",
      "string:0000" },
    /* numberformat228, 229 and 217: the adjustments of 4.7.4 */
    { "format-number(0, '#.#')", "string:.0" },
    { "format-number(0, '.#')", "string:.0" },
    { "format-number(0.2, '#.')", "string:0" },
    { "format-number(0.2, '#.suffix')", "string:0suffix" },
    { "format-number(xs:integer(0), '###.###')", "string:.0" },
    /* numberformat231 to 233: '#e0' keeps its decimal separator (D61) */
    { "format-number(0.2, '#e0')", "string:0.2e0" },
    { "format-number(1.2, '#e0')", "string:0.1e1" },
    { "format-number(0.2, '0e0')", "string:2e-1" },
    { "format-number(12345.678, '999.99e99')", "string:123.46e02" },
    /* cbcl-fn-format-number-015: irregular grouping */
    { "format-number(xs:decimal('123456789'), '###,##,00')",
      "string:12345,67,89" },
    { "format-number(xs:double('123456789'), '###,##,00')",
      "string:12345,67,89" }
};

/* Values: types, sizes, rounding, signs, NaN and infinity */
static const xp3EvalCase numberValueCases[] = {
    { "format-number(xs:double('NaN'), '0')", "string:NaN" },
    { "format-number(xs:double('NaN'), 'a0b;c0d')", "string:NaN" },
    { "format-number(xs:double('NaN'), '0%')", "string:NaN" },
    { "format-number(xs:double('INF'), '0')", "string:Infinity" },
    { "format-number(xs:double('-INF'), '0')", "string:-Infinity" },
    { "format-number(xs:double('INF'), 'a0b;c0d')", "string:aInfinityb" },
    { "format-number(xs:double('-INF'), 'a0b;c0d')", "string:cInfinityd" },
    { "format-number(xs:double('-INF'), 'a0b')", "string:-aInfinityb" },
    { "format-number(xs:double('INF'), '0%')", "string:Infinity%" },
    { "format-number(xs:double('INF'), '0.0e0')", "string:Infinity" },
    { "format-number(xs:float('INF'), '#,##0')", "string:Infinity" },
    /* Rounding half to even, on the decimal */
    { "format-number(0.4, '#')", "string:0" },
    { "format-number(0.5, '#')", "string:0" },
    { "format-number(1.5, '0')", "string:2" },
    { "format-number(2.5, '0')", "string:2" },
    { "format-number(3.5, '0')", "string:4" },
    { "format-number(0.125, '0.00')", "string:0.12" },
    { "format-number(0.135, '0.00')", "string:0.14" },
    { "format-number(1.005, '0.00')", "string:1.00" },
    { "format-number(9.995, '0.00')", "string:10.00" },
    { "format-number(99.96, '#.#')", "string:100.0" },
    { "format-number(99.96, '#.')", "string:100" },
    { "format-number(0.0049, '0.00')", "string:0.00" },
    { "format-number(0.00500001, '0.00')", "string:0.01" },
    /* Doubles and floats from their shortest decimal (D59) */
    { "format-number(0.125e0, '0.00')", "string:0.12" },
    { "format-number(0.135e0, '0.00')", "string:0.14" },
    { "format-number(1.005e0, '0.00')", "string:1.00" },
    { "format-number(2.675e0, '0.00')", "string:2.68" },
    { "format-number(0.1e0, '0.00000000000000000000')",
      "string:0.10000000000000000000" },
    { "format-number(0.1e0, '0.####################')", "string:0.1" },
    /* Saxon widens the float: 0.10000000149011612 */
    { "format-number(xs:float('0.1'), '0.####################')",
      "string:0.1" },
    /* Saxon: 340,282,346,638,528,860,000,000,... */
    { "format-number(xs:float('3.4028235E38'), '#,##0')",
      "string:340,282,350,000,000,000,000,000,000,000,000,000,000" },
    { "format-number(1e21, '#,##0')",
      "string:1,000,000,000,000,000,000,000" },
    { "matches(format-number(1e308, '0'), '^10{308}$')", "boolean:true" },
    { "format-number(1.7976931348623157e308, '0.0e0')", "string:1.8e308" },
    /* The fewest digits, where Saxon gives 4.9e-324 */
    { "format-number(4.9e-324, '0.0###e0')", "string:5.0e-324" },
    { "format-number(1e-10, '0.############')", "string:0.0000000001" },
    /* Decimals exactly */
    { "format-number(123456789012345678901234567890.123456789, "
      "'#,##0.000000000')",
      "string:123,456,789,012,345,678,901,234,567,890.123456789" },
    { "format-number(123456789012345678901234567890, '#,##0')",
      "string:123,456,789,012,345,678,901,234,567,890" },
    { "format-number(0.000000000000000000000000000001, '0.0e0')",
      "string:1.0e-30" },
    { "format-number(xs:byte(-5), '00')", "string:-05" },
    { "format-number(xs:unsignedLong(18446744073709551615), '#,###')",
      "string:18,446,744,073,709,551,615" },
    /* Negative values, zero and negative zero */
    { "format-number(-5, '0')", "string:-5" },
    { "format-number(-5, '0;(0)')", "string:(5)" },
    { "format-number(5, '0;(0)')", "string:5" },
    { "format-number(-5, '0.0;(#)')", "string:(5)" },
    { "format-number(-1234.5, '#,##0.00;(#)')", "string:(1234)" },
    { "format-number(-5, 'a0b;c0d')", "string:c5d" },
    { "format-number(5, 'a0b;c0d')", "string:a5b" },
    { "format-number(-5, 'a0b')", "string:-a5b" },
    { "format-number(-5, '0;0')", "string:5" },
    { "format-number(-0.5, '0')", "string:-0" },
    { "format-number(-0.4, '#')", "string:-0" },
    { "format-number(-0.04, '#.#')", "string:-.0" },
    { "format-number(-0.04, '0.#')", "string:-0" },
    { "format-number(-0.001, '0.00')", "string:-0.00" },
    { "format-number(-0.001, '0.00;(0.00)')", "string:(0.00)" },
    { "format-number(-0.001e0, '0.00')", "string:-0.00" },
    { "format-number(-0e0, '0')", "string:-0" },
    { "format-number(-0e0, '0;(0)')", "string:(0)" },
    { "format-number(-0e0, '#.#')", "string:-.0" },
    { "format-number(0e0, '0;(0)')", "string:0" },
    { "format-number(-0.0, '0;(0)')", "string:0" },
    /* Nothing would be printed: 4.7.4 asks for a fraction digit */
    { "format-number(0, '#.#')", "string:.0" },
    { "format-number(0, '#.0')", "string:.0" },
    { "format-number(0, '#.00')", "string:.00" },
    { "format-number(0.04, '.#')", "string:.0" },
    { "format-number(0.4, '.#')", "string:.4" }
};

/* Grouping, percent and per-mille, the shapes of pictures */
static const xp3EvalCase numberPictureCases[] = {
    { "format-number(1234.5678, '#,##0.00')", "string:1,234.57" },
    { "format-number(1234.5678, '#,###.##')", "string:1,234.57" },
    { "format-number(1234567.891, '#,##,##0.###')", "string:12,34,567.891" },
    { "format-number(12, '0000')", "string:0012" },
    { "format-number(12, '00,000')", "string:00,012" },
    { "format-number(12, '#,#00,000')", "string:00,012" },
    { "format-number(1234567, '###,#')", "string:123456,7" },
    { "format-number(1234567, '#,#')", "string:1,2,3,4,5,6,7" },
    { "format-number(1234567, '#####,###')", "string:1234,567" },
    { "format-number(123, ',0')", "string:1,2,3" },
    { "format-number(5, ',0')", "string:5" },
    /* Grouping in the fraction part, counted from the separator, where
     * Saxon puts the separators elsewhere */
    { "format-number(1234567.891, '#,##0.0,0,0')",
      "string:1,234,567.8,9,1" },
    { "format-number(1234567.891, '0,0.0,0')", "string:1,2,3,4,5,6,7.8,9" },
    { "format-number(1234567.891234, '#,##0.000,000')",
      "string:1,234,567.891,234" },
    { "format-number(1234567.891234, '#,##0.00,0000')",
      "string:1,234,567.89,1234" },
    { "format-number(5, '0.0,')", "string:5.0" },
    { "format-number(1.5, '0.0,#')", "string:1.5" },
    { "format-number(1.25, '0.0,#')", "string:1.2,5" },
    /* Percent and per-mille, in the type of the value */
    { "format-number(0.25, '0%')", "string:25%" },
    { "format-number(0.25, '%0')", "string:%25" },
    { "format-number(0.255, '0%')", "string:26%" },
    { "format-number(0.255, '0.0%')", "string:25.5%" },
    { "format-number(0.25, '0" PER_MILLE "')", "string:250" PER_MILLE },
    { "format-number(0.25, '0%;0" PER_MILLE "')", "string:25%" },
    { "format-number(-0.25, '0%;0" PER_MILLE "')",
      "string:250" PER_MILLE },
    { "format-number(-0.25, '0%;(0)')", "string:(0)" },
    { "format-number(0.007e0, '0.0" PER_MILLE "')", "string:7.0" PER_MILLE },
    { "matches(format-number(1e306, '0%'), '^10{308}%$')", "boolean:true" },
    { "format-number(1.7e308, '0%')", "string:Infinity%" },
    { "format-number(xs:float('3e38'), '0%')", "string:Infinity%" },
    { "format-number(1.7e308, '0" PER_MILLE "')",
      "string:Infinity" PER_MILLE },
    /* Exponents (XPath 3.1) */
    { "format-number(1234.5678, '0.0e0')", "string:1.2e3" },
    { "format-number(1234.5678, '00.0e0')", "string:12.3e2" },
    { "format-number(1234.5678, '0.000e00')", "string:1.235e03" },
    { "format-number(1234.5678, '#0.0e0')", "string:1.2e3" },
    { "format-number(1234.5678, '###0.0e0')", "string:1.2e3" },
    { "format-number(1234.5678, '0.###e0')", "string:1.235e3" },
    { "format-number(1234.5678, '.00e0')", "string:.12e4" },
    { "format-number(1234.5678, '#.00e0')", "string:0.12e4" },
    { "format-number(1234.5678, '0e0')", "string:1e3" },
    { "format-number(1234.5678, '#e0')", "string:0.1e4" },
    { "format-number(0.00012345, '0.00e0')", "string:1.23e-4" },
    { "format-number(0.00012345, '0.00e000')", "string:1.23e-004" },
    { "format-number(0, '0.0e0')", "string:0.0e0" },
    { "format-number(0, '#.#e0')", "string:0e0" },
    { "format-number(-1234.5678, '0.0e0')", "string:-1.2e3" },
    { "format-number(9.99, '0.0e0')", "string:10.0e0" },
    { "format-number(999.9, '00.0e0')", "string:100.0e1" },
    { "format-number(1234.5678, '#,##0.0e0')", "string:1.2e3" },
    { "format-number(12345678, '0,000.0e0')", "string:1,234.6e4" },
    { "format-number(1234.5678, '0.0e0x')", "string:1.2e3x" },
    /* An exponent separator that isn't between active characters is
     * passive; Saxon drops it at the end */
    { "format-number(1234.5678, '0.0e')", "string:1234.6e" },
    { "format-number(1234.5678, '0.0ex')", "string:1234.6ex" },
    { "format-number(1234.5678, 'e0')", "string:e1235" },
    /* Passive characters, prefixes and suffixes; no quoting */
    { "format-number(5, '#')", "string:5" },
    { "format-number(5, '1')", "string:5" },
    { "format-number(5, '-0')", "string:-5" },
    { "format-number(-5, '-0')", "string:--5" },
    { "format-number(5, \"'0'\")", "string:'5'" },
    { "format-number(5, \"0'x'\")", "string:5'x'" },
    { "format-number(5, 'a0.0b')", "string:a5.0b" },
    { "format-number(5, '0" AR0 "')", "string:5" AR0 },
    { "format-number(5.5, '#.')", "string:6" },
    { "format-number(5.5, '0.')", "string:6" },
    { "format-number(5.5, '.0')", "string:5.5" },
    { "format-number(0.5, '.0')", "string:.5" },
    { "format-number(0.5, '#.#')", "string:.5" },
    { "format-number(1234.5, '" CURRENCY "#,##0.00')",
      "string:" CURRENCY "1,234.50" },
    { "format-number(1234.5, '#,##0.00 EUR')", "string:1,234.50 EUR" },
    { "format-number(1234.5, 'x#y')", "string:x1234y" }
};

/* Named formats: the probes' de, f:ch, alt and wide, and a format
 * outside the BMP */
static const xp3EvalCase numberFormatCases[] = {
    { "format-number(1234.5, '#.##0,00', 'de')", "string:1.234,50" },
    { "format-number(1234.5, '#.##0,00', ' de ')", "string:1.234,50" },
    { "format-number(1234.5, '#.##0,00', 'Q{}de')", "string:1.234,50" },
    { "format-number(1234.5, '#,##0.00', 'de')", "error:FODF1310" },
    { "format-number(-1234.5, \"#'##0.00\", 'f:ch')",
      "string:" MINUS "1'234.50" },
    { "format-number(-1234.5, \"#'##0.00\", 'Q{" FORMATS_NS "}ch')",
      "string:" MINUS "1'234.50" },
    { "format-number(-1234.5, \"#'##0.00;(#)\", 'f:ch')",
      "string:(1234)" },
    { "format-number(xs:double('NaN'), '0', 'f:ch')",
      "string:keine Zahl" },
    { "format-number(xs:double('-INF'), '0', 'f:ch')",
      "string:" MINUS "unendlich" },
    { "format-number(xs:double('INF'), '0%', 'f:ch')",
      "string:unendlich%" },
    { "format-number(-1234.5, '-0', 'f:ch')", "string:" MINUS "-1234" },
    { "format-number(1234.5, '@,@@" AR0 "." AR0 AR0 "', 'alt')",
      "string:" AR1 "," AR2 AR3 AR4 "." AR5 AR0 },
    { "format-number(-1234.5, '@,@@" AR0 "." AR0 AR0 "|(@)', 'alt')",
      "string:(" AR1 AR2 AR3 AR4 ")" },
    { "format-number(0.25, '" AR0 "p', 'alt')", "string:" AR2 AR5 "p" },
    { "format-number(0.25, '" AR0 "m', 'alt')",
      "string:" AR2 AR5 AR0 "m" },
    { "format-number(0.25, '" AR0 "%', 'alt')", "string:" AR0 "%" },
    { "format-number(1234.5, '" AR0 "." AR0 "E" AR0 "', 'alt')",
      "string:" AR1 "." AR2 "E" AR3 },
    { "format-number(-0.00012, '" AR0 "." AR0 "E" AR0 "', 'alt')",
      "string:-" AR1 "." AR2 "E-" AR4 },
    { "format-number(1234.5, '" AR0 "." AR0 "e" AR0 "', 'alt')",
      "error:FODF1310" },
    { "format-number(1234.5, '#,##0.00', 'alt')", "error:FODF1310" },
    { "format-number(1234.5, '0.0', 'alt')", "error:FODF1310" },
    { "format-number(1234.5, '" AR1 "', 'alt')",
      "string:" AR1 AR2 AR3 AR4 },
    { "format-number(1234.5, '" AR9 AR6 "', 'alt')",
      "string:" AR1 AR2 AR3 AR4 },
    { "format-number(0.25, '0" SMILE "', 'wide')", "string:25" SMILE },
    { "format-number(1234.5, '0.0x0', 'wide')", "string:1.2x3" },
    { "format-number(1234.5, '0.0x', 'wide')", "string:1234.5x" },
    { "format-number(1234.5, '0.0e0', 'wide')", "error:FODF1310" },
    { "format-number(1234567.25, '#" AEGEAN "##" OS0 SMILE OS0 "#', "
      "'osmanya')",
      "string:" OS1 AEGEAN OS2 OS3 OS4 AEGEAN "\xF0\x90\x92\xA5"
      "\xF0\x90\x92\xA6\xF0\x90\x92\xA7" SMILE OS2 "\xF0\x90\x92\xA5" }
};

static const xp3EvalCase numberErrorCases[] = {
    /* FODF1280: the name is invalid, unbound or not declared */
    { "format-number(1234.5, '#,##0.00', '')", "error:FODF1280" },
    { "format-number(1234.5, '#,##0.00', '   ')", "error:FODF1280" },
    { "format-number(1234.5, '#,##0.00', 'nope')", "error:FODF1280" },
    { "format-number(1234.5, '#,##0.00', 'x:nope')", "error:FODF1280" },
    { "format-number(1234.5, '#,##0.00', 'x:de')", "error:FODF1280" },
    { "format-number(1234.5, '#,##0.00', '1bad')", "error:FODF1280" },
    { "format-number(1234.5, '#,##0.00', 'f:nope')", "error:FODF1280" },
    { "format-number(1234.5, '#,##0.00', 'f:de')", "error:FODF1280" },
    { "format-number(1234.5, '#,##0.00', 'Q{" FORMATS_NS "}de')",
      "error:FODF1280" },
    { "format-number(1234.5, '#,##0.00', 'Q{}')", "error:FODF1280" },
    { "format-number(1234.5, '#,##0.00', 'Q{x{y}de')", "error:FODF1280" },
    { "format-number(1234.5, '#,##0.00', 'f:')", "error:FODF1280" },
    { "format-number(1234.5, '#,##0.00', 'd e')", "error:FODF1280" },
    /* FODF1310: the rules of 4.7.3 */
    { "format-number(5, '')", "error:FODF1310" },
    { "format-number(5, 'abc')", "error:FODF1310" },
    { "format-number(5, ';')", "error:FODF1310" },
    { "format-number(-5, '0;')", "error:FODF1310" },
    { "format-number(-5, ';0')", "error:FODF1310" },
    { "format-number(-5, '0;0;0')", "error:FODF1310" },
    { "format-number(5, '.')", "error:FODF1310" },
    { "format-number(5, ',')", "error:FODF1310" },
    { "format-number(5, '0,')", "error:FODF1310" },
    { "format-number(5, '0,,0')", "error:FODF1310" },
    { "format-number(5, '0,.0')", "error:FODF1310" },
    { "format-number(5, '0.,0')", "error:FODF1310" },
    { "format-number(5, '0.0.0')", "error:FODF1310" },
    { "format-number(5, '0#')", "error:FODF1310" },
    { "format-number(5, '0.#0')", "error:FODF1310" },
    { "format-number(5, '#0#.0')", "error:FODF1310" },
    { "format-number(5, '0a0')", "error:FODF1310" },
    { "format-number(5, '0 0')", "error:FODF1310" },
    { "format-number(5, '0%0')", "error:FODF1310" },
    { "format-number(5, '%')", "error:FODF1310" },
    { "format-number(0.25, '0%%')", "error:FODF1310" },
    { "format-number(0.25, '0%" PER_MILLE "')", "error:FODF1310" },
    { "format-number(5, '" AR1 "')", "error:FODF1310" },
    { "format-number(1234.5678, '0.0e#')", "error:FODF1310" },
    { "format-number(1234.5678, '0.0e0e0')", "error:FODF1310" },
    { "format-number(1234.5678, '0.0e0%')", "error:FODF1310" },
    { "format-number(1234.5678, '0.0E0')", "error:FODF1310" },
    { "format-number(1234.5678, '0.0e-0')", "error:FODF1310" },
    { "format-number(1234.5678, '0.0e0,0')", "error:FODF1310" },
    { "format-number(1234.5678, '0e0.0')", "error:FODF1310" },
    { "format-number(1234.5678, '0,e0')", "error:FODF1310" },
    { "format-number(1234.5678, '.e0')", "error:FODF1310" },
    /* The types of the arguments */
    { "format-number('5', '0')", "error:XPTY0004" },
    { "format-number(5, ())", "error:XPTY0004" }
};

static void
testFormatNumber(void) {
    CHECK_CASES(numberSpecCases);
    CHECK_CASES(numberQt3Cases);
    CHECK_CASES(numberValueCases);
    CHECK_CASES(numberPictureCases);
    CHECK_CASES(numberFormatCases);
    CHECK_CASES(numberErrorCases);
}

/* A picture with many digits works within the limit */
static void
testNumberLargePicture(void) {
    checkEval("string-length(format-number(1, string-join((1 to 100000) ! "
              "'0')))", "integer:100000");
    checkEval("string-length(format-number(1, '0.' || string-join((1 to "
              "100000) ! '0') || 'e0'))", "integer:100004");
    checkEval("string-length(format-number(1, '0e' || string-join((1 to "
              "100000) ! '0')))", "integer:100002");
}

/*
 * Language levels: format-number is a 3.0 function, and before 3.1 the
 * exponent separator is a passive character. The other rules are those
 * of 3.1 at both levels (D60).
 */
static void
testNumberLevels(void) {
    static const struct {
        const char *expr;
        const char *expected;
    } cases[] = {
        { "format-number(1234.5678, '0.0e0')", "error:FODF1310" },
        { "format-number(12345.678, '9.9999e999')", "error:FODF1310" },
        { "format-number(1234.5678, '0.0e')", "string:1234.6e" },
        { "format-number(1234.5678, 'e0')", "string:e1235" },
        { "format-number(1234.5678, '00.000E0', 'fortran')",
          "error:FODF1310" },
        { "format-number(1234.5, '0.0x', 'wide')", "string:1234.5x" },
        { "format-number(0, '#.#')", "string:.0" },
        { "format-number(0.2, '#.')", "string:0" },
        { "format-number(12345.678, '#,')", "error:FODF1310" },
        { "format-number(12345.678, '#,,###')", "error:FODF1310" },
        { "format-number(xs:decimal('123456789'), '###,##,00')",
          "string:12345,67,89" },
        { "format-number(1234.5, '#.##0,00', 'de')", "string:1.234,50" }
    };
    xp3StaticContext *ctx = xp3NewStaticContext();
    char actual[256];
    size_t i;

    if ((ctx == NULL) || (declareFormats(ctx) < 0) ||
        (xp3SetStaticContextLanguageLevel(ctx, XP3_XPATH_20) < 0)) {
        check(0, "context created");
        xp3FreeStaticContext(ctx);
        return;
    }
    run(ctx, dynamic, "format-number(1, '0')", actual, sizeof(actual));
    check(strcmp(actual, "error:XPST0017") == 0,
          "fn:format-number is not in XPath 2.0");
    xp3SetStaticContextLanguageLevel(ctx, XP3_XPATH_30);
    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        run(ctx, dynamic, cases[i].expr, actual, sizeof(actual));
        if (strcmp(actual, cases[i].expected) != 0)
            xp3TestFail("%s at 3.0\n  expected: %s\n  actual:   %s",
                        cases[i].expr, cases[i].expected, actual);
    }
    xp3FreeStaticContext(ctx);
}

/* Whether an expression compiles to a constant with a context */
static int
isFoldedWith(const xp3StaticContext *ctx, const char *expr,
             const char *expected) {
    xp3Expr *compiled = xp3Compile(ctx, BAD_CAST expr, NULL);
    const xp3AstNode *root;
    int folded = 0;

    if (compiled == NULL) {
        xp3TestFail("%s doesn't compile", expr);
        return(-1);
    }
    root = compiled->ast->root;
    if (root->kind == XP3_AST_CONSTANT) {
        xmlChar *value = xp3SequenceStringValue(root->value, 0);

        folded = 1;
        if ((value == NULL) || (strcmp((const char *) value, expected) != 0))
            folded = -1;
        xmlFree(value);
    }
    xp3FreeExpr(compiled);
    return(folded);
}

/*
 * Folding and the formats an expression keeps: format-number#2 depends
 * on the static context only and folds, with the declared unnamed
 * format; #3 is context-dependent in the generated table and doesn't.
 * Only calls of format-number copy the formats, and only if there are
 * any.
 */
static void
testNumberFolding(void) {
    static const xp3DecimalFormatSetting unnamed[] = {
        { XP3_DECIMAL_FORMAT_DECIMAL_SEPARATOR, BAD_CAST "," },
        { XP3_DECIMAL_FORMAT_GROUPING_SEPARATOR, BAD_CAST "." }
    };
    xp3StaticContext *ctx = xp3NewStaticContext();
    xp3Expr *compiled;

    check(isFolded("format-number(1234.5, '#,##0.0')") == 1,
          "format-number#2 is folded");
    check(isFolded("format-number(1234.5, '#,##0.0', ())") == 0,
          "format-number#3 is not");
    check(isFolded("format-number(1, 'x')") == 0,
          "an error stays for the evaluation");
    if ((ctx == NULL) ||
        (xp3DeclareDecimalFormat(ctx, NULL, NULL, unnamed, 2) < 0)) {
        check(0, "context created");
        xp3FreeStaticContext(ctx);
        return;
    }
    check(isFoldedWith(ctx, "format-number(1234.5, '#.##0,0')",
                       "1.234,5") == 1,
          "folding uses the declared unnamed format");

    compiled = xp3Compile(ctx, BAD_CAST "string(1)", NULL);
    check((compiled != NULL) && (compiled->decimalFormats == NULL),
          "an expression without format-number keeps no formats");
    xp3FreeExpr(compiled);
    compiled = xp3Compile(ctx, BAD_CAST "format-number(1, '0', 'x')", NULL);
    check((compiled != NULL) && (compiled->decimalFormats != NULL) &&
          (compiled->namespaces != NULL),
          "format-number#3 keeps the formats and the namespaces");
    xp3FreeExpr(compiled);
    compiled = xp3Compile(NULL, BAD_CAST "format-number(1, '0', 'x')", NULL);
    check((compiled != NULL) && (compiled->decimalFormats == NULL),
          "without declared formats nothing is copied");
    xp3FreeExpr(compiled);
    xp3FreeStaticContext(ctx);
}

/*
 * Random decimals and pictures without percent, per-mille or exponent:
 * the result without prefix, suffix and grouping, read back, is the
 * value rounded half to even to the maximum fraction size
 */

/* Digit families and grouping separators of the formats the property
 * test uses: the default, de and osmanya */
static const struct {
    const char *name;           /* the third argument */
    int zero;
    int grouping;
    int decimal;
} propertyFormats[] = {
    { "()", '0', ',', '.' },
    { "'de'", '0', '.', ',' },
    { "'osmanya'", 0x104A0, 0x10100, 0x1F600 }
};

/* A random digit string of up to max digits, at least min */
static void
appendDigits(char *out, size_t size, int min, int max) {
    int count = min + randomBelow(max - min + 1);
    int i;

    for (i = 0; i < count; i++)
        appendChar(out, size, '0' + randomBelow(10));
}

/* A random decimal literal, maybe negative */
static void
randomDecimal(char *out, size_t size) {
    out[0] = 0;
    if (randomBelow(3) == 0)
        appendChar(out, size, '-');
    appendDigits(out, size, 1, 15);
    if (randomBelow(4) != 0) {
        appendChar(out, size, '.');
        appendDigits(out, size, 1, 12);
    }
}

/*
 * A random valid picture in a format: optional digits, then mandatory
 * ones with grouping separators between digit signs, maybe a fraction
 * of mandatory, then optional digits, with grouping separators between
 * them, and a passive prefix and suffix. *maxFraction is set to its
 * digit signs after the decimal separator.
 */
static void
randomNumberPicture(char *out, size_t size, int format, int *maxFraction) {
    int zero = propertyFormats[format].zero;
    int grouping = propertyFormats[format].grouping;
    int optional = randomBelow(4);
    int mandatory = 1 + randomBelow(4);
    int fractionMandatory = randomBelow(3);
    int fractionOptional = randomBelow(4);
    int i;

    out[0] = 0;
    if (randomBelow(2) == 0)
        appendChar(out, size, 'a');
    for (i = 0; i < optional + mandatory; i++) {
        if ((i > 0) && (randomBelow(3) == 0))
            appendChar(out, size, grouping);
        if (i < optional)
            appendChar(out, size, '#');
        else
            appendChar(out, size, zero + randomBelow(10));
    }
    *maxFraction = 0;
    if (randomBelow(3) != 0) {
        appendChar(out, size, propertyFormats[format].decimal);
        for (i = 0; i < fractionMandatory + fractionOptional; i++) {
            if ((i > 0) && (randomBelow(3) == 0))
                appendChar(out, size, grouping);
            if (i < fractionMandatory)
                appendChar(out, size, zero + randomBelow(10));
            else
                appendChar(out, size, '#');
        }
        *maxFraction = fractionMandatory + fractionOptional;
    }
    if (randomBelow(2) == 0)
        appendChar(out, size, 'z');
}

/*
 * Read a formatted number back as a decimal literal: drop the prefix a
 * and the suffix z, keep a minus sign, map digits of the family to
 * ASCII and the decimal separator to a point, and skip the grouping
 * separators. Returns 0, or -1 if an unexpected character is found.
 */
static int
readNumberBack(const char *result, int format, char *out, size_t size) {
    size_t len = strlen(result);
    size_t pos = 0;

    out[0] = 0;
    while (pos < len) {
        int c = xp3NextChar(BAD_CAST result, len, &pos);
        int zero;
        int value = xp3UnicodeDigitValue(c, &zero);

        if ((value >= 0) && (zero == propertyFormats[format].zero))
            appendChar(out, size, '0' + value);
        else if (c == propertyFormats[format].decimal)
            appendChar(out, size, '.');
        else if (c == '-')
            appendChar(out, size, '-');
        else if ((c != propertyFormats[format].grouping) && (c != 'a') &&
                 (c != 'z'))
            return(-1);
    }
    return(0);
}

static void
testRandomNumbers(void) {
    int failures = 0;
    int i;

    for (i = 0; i < 500; i++) {
        int format = randomBelow(3);
        char picture[256];
        char number[64];
        char expr[512];
        char actual[1024];
        char back[256];
        char check1[512];
        char check2[512];
        int maxFraction;

        randomNumberPicture(picture, sizeof(picture), format, &maxFraction);
        randomDecimal(number, sizeof(number));
        snprintf(expr, sizeof(expr), "format-number(%s, '%s', %s)", number,
                 picture, propertyFormats[format].name);
        run(optimized, dynamic, expr, actual, sizeof(actual));
        if ((strncmp(actual, "string:", 7) != 0) ||
            (readNumberBack(actual + 7, format, back, sizeof(back)) < 0)) {
            xp3TestFail("%s gave %s", expr, actual);
            failures++;
        } else {
            snprintf(expr, sizeof(expr), "xs:decimal('%s') eq "
                     "round-half-to-even(%s, %d)", back, number,
                     maxFraction);
            run(optimized, dynamic, expr, check1, sizeof(check1));
            if (strcmp(check1, "boolean:true") != 0) {
                snprintf(check2, sizeof(check2), "%s", actual + 7);
                xp3TestFail("format-number(%s, '%s', %s) gave %s, read back "
                            "as %s", number, picture,
                            propertyFormats[format].name, check2, back);
                failures++;
            }
        }
        if (failures > 5)
            break;
    }
    check(failures == 0, "random numbers and pictures read back");
}

/*
 * Allocation failures: every function, the paths with words, names,
 * letters and prefixes, unfolded
 */

static const char xp3AllocExpr[] =
    "string-join(("
    "format-integer(1234567, '#,##0'), "
    "format-integer(21, 'Ww;o'), "
    "format-integer(1994, 'I'), "
    "format-integer(28, 'a'), "
    "format-integer(-5, '" CIRCLED_1 "'), "
    "format-integer(1234, '" AR1 ";o', 'de'), "
    "format-date(xs:date('2026-03-05'), "
    "'[FNn,*-3] [D1o] [MNn] [Y] [W]', 'de', 'CE', ()), "
    "format-time(xs:time('13:07:09.5+05:30'), "
    "'[h]:[m01] [Pn] [f001] [z]'), "
    "format-dateTime(xs:dateTime('2026-03-05T13:07:09Z'), "
    "'[Y0001]-[M01]-[D01] [ZZ] [Z0t] [Yw]', (), 'xs:cal', ())"
    "), ' ')";

static const char xp3AllocExpected[] =
    "string:1,234,567 Twenty-First MCMXCIV ab -" CIRCLED_5 " "
    AR1 AR2 AR3 AR4 "th "
    "[Calendar: AD][Language: en]Thu 5th March 2026 10 "
    "1:07 p.m. 500 GMT+05:30 "
    "[Calendar: AD]2026-03-05 Z Z two thousand and twenty six";

/* The paths of format-number that allocate: named formats with their
 * prefix, a negative sub-picture, grouping in both parts, an exponent,
 * percent, doubles, a large decimal, NaN and infinity */
static const char xp3NumberAllocExpr[] =
    "string-join(("
    "format-number(-1234567.891, '#,##0.0,0#;(#,##0.00)'), "
    "format-number(-5, '0', 'f:ch'), "
    "format-number(1234.5678, '00.000E0', 'fortran'), "
    "format-number(0.255, '0.0%'), "
    "format-number(2.675e0, '#.##0,00', ' Q{}de '), "
    "format-number(123456789012345678901234567890.5, '#,##0'), "
    "format-number(xs:double('-INF'), '0', 'f:ch'), "
    "format-number((), '0', 'f:ch'), "
    "format-number(1234.5, '" AR0 "." AR0 "E" AR0 "', 'alt')"
    "), ' ')";

static const char xp3NumberAllocExpected[] =
    "string:(1,234,567.89) " MINUS "5 12.346E2 25.5% 2,68 "
    "123,456,789,012,345,678,901,234,567,890 " MINUS "unendlich "
    "keine Zahl " AR1 "." AR2 "E" AR3;

static void
testNumberAllocationFailures(void) {
    char actual[1024];
    int i;

    run(plain, dynamic, xp3NumberAllocExpr, actual, sizeof(actual));
    if (strcmp(actual, xp3NumberAllocExpected) != 0) {
        xp3TestFail("format-number gave %s", actual);
        return;
    }
    if (!xp3TestAllocInstall()) {
        xp3TestSkip("this libxml2 ignores xmlMemSetup()");
        xp3TestAllocRestore();
        return;
    }
    for (i = 0; i < 5000; i++) {
        xp3TestAllocFailAt(i);
        run(plain, dynamic, xp3NumberAllocExpr, actual, sizeof(actual));
        if (!xp3TestAllocFailed()) {
            xp3TestAllocFailAt(-1);
            check(strcmp(actual, xp3NumberAllocExpected) == 0,
                  "format-number completes after allocation failures");
            break;
        }
        xp3TestAllocFailAt(-1);
        if (strcmp(actual, "error:NO_MEMORY") != 0) {
            xp3TestFail("allocation failure %d gave %s", i, actual);
            break;
        }
    }
    check((i > 0) && (i < 5000), "format-number failure points exercised");
    xp3TestAllocRestore();
}

static void
testAllocationFailures(void) {
    char actual[1024];
    int i;

    run(plain, dynamic, xp3AllocExpr, actual, sizeof(actual));
    if (strcmp(actual, xp3AllocExpected) != 0) {
        xp3TestFail("the functions gave %s", actual);
        return;
    }
    if (!xp3TestAllocInstall()) {
        xp3TestSkip("this libxml2 ignores xmlMemSetup()");
        xp3TestAllocRestore();
        return;
    }
    for (i = 0; i < 5000; i++) {
        xp3TestAllocFailAt(i);
        run(plain, dynamic, xp3AllocExpr, actual, sizeof(actual));
        if (!xp3TestAllocFailed()) {
            xp3TestAllocFailAt(-1);
            check(strcmp(actual, xp3AllocExpected) == 0,
                  "the functions complete after allocation failures");
            break;
        }
        xp3TestAllocFailAt(-1);
        if (strcmp(actual, "error:NO_MEMORY") != 0) {
            xp3TestFail("allocation failure %d gave %s", i, actual);
            break;
        }
    }
    check((i > 0) && (i < 5000), "allocation failure points exercised");
    xp3TestAllocRestore();
}

int
main(void) {
    xmlInitParser();

    optimized = xp3NewStaticContext();
    plain = xp3NewStaticContext();
    dynamic = xp3NewDynamicContext();
    if ((optimized == NULL) || (plain == NULL) || (dynamic == NULL) ||
        (declareFormats(optimized) < 0) || (declareFormats(plain) < 0)) {
        check(0, "contexts created");
        return(xp3TestDone());
    }
    plain->noOptimize = 1;

    XP3_TEST_RUN(testFormatInteger);
    XP3_TEST_RUN(testFormatDate);
    XP3_TEST_RUN(testLargeWidth);
    XP3_TEST_RUN(testLevels);
    XP3_TEST_RUN(testFolding);
    XP3_TEST_RUN(testCalendarNamespaces);
    XP3_TEST_RUN(testRandomPatterns);
    XP3_TEST_RUN(testAllocationFailures);
    XP3_TEST_RUN(testFormatNumber);
    XP3_TEST_RUN(testNumberLargePicture);
    XP3_TEST_RUN(testNumberLevels);
    XP3_TEST_RUN(testNumberFolding);
    XP3_TEST_RUN(testRandomNumbers);
    XP3_TEST_RUN(testNumberAllocationFailures);

    xp3FreeStaticContext(optimized);
    xp3FreeStaticContext(plain);
    xp3FreeDynamicContext(dynamic);
    return(xp3TestDone());
}
