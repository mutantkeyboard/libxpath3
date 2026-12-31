/*
 * xp3func.c: the table of built-in functions
 *
 * Every function of F&O 3.1 in the fn, math, map and array namespaces,
 * with one entry per arity: its signature, the first language level
 * that has it, and its properties. Static analysis checks function
 * calls and named function references against it (XPST0017), so a
 * 3.0 or 3.1 function is unknown at a lower language level, as in the
 * static context of that version.
 *
 * The table itself is codegen/functions.inc, generated from the W3C
 * specifications by codegen/genFunctions.py, with the types of the
 * parameters and results that the function conversion rules need.
 * Constructor functions such as xs:integer() (F&O 3.1, 18) are not in
 * it: they follow from the atomic types in xp3types.c.
 *
 * The implementations are bound below, by the ids the generator gives
 * the signatures. A signature without one compiles, and raises
 * UNSUPPORTED when it is called (doc/DESIGN.md 7.2).
 *
 * The signature text is the one of F&O 3.1 at every level. Where a
 * type changed between the versions, as the argument of
 * fn:string-join did, the 3.1 type applies at level 2.0 and 3.0 too:
 * the level restricts which functions exist, not their types
 * (doc/DESIGN.md 5.1).
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <stddef.h>
#include <string.h>

#include <libxml/xmlstring.h>

#include "private/xp3context.h"
#include "private/xp3func.h"
#include "private/xp3static.h"

#include "codegen/functions.inc"

#define XP3_TABLE_SIZE(t) (sizeof(t) / sizeof((t)[0]))

/* The implementations, by signature; NULL for not implemented yet */
static const xp3FuncImpl xp3FuncImpls[XP3_FUNC_ID_COUNT] = {
    /* Accessors (F&O 3.1, 2) */
    [XP3_FN_NODE_NAME_0] = xp3FnNodeName,
    [XP3_FN_NODE_NAME_1] = xp3FnNodeName,
    [XP3_FN_STRING_0] = xp3FnString,
    [XP3_FN_STRING_1] = xp3FnString,
    [XP3_FN_DATA_0] = xp3FnData,
    [XP3_FN_DATA_1] = xp3FnData,
    [XP3_FN_BASE_URI_0] = xp3FnBaseUri,
    [XP3_FN_BASE_URI_1] = xp3FnBaseUri,
    [XP3_FN_DOCUMENT_URI_0] = xp3FnDocumentUri,
    [XP3_FN_DOCUMENT_URI_1] = xp3FnDocumentUri,
    [XP3_FN_NILLED_0] = xp3FnNilled,
    [XP3_FN_NILLED_1] = xp3FnNilled,
    /* Errors and tracing (3) */
    [XP3_FN_ERROR_0] = xp3FnError,
    [XP3_FN_ERROR_1] = xp3FnError,
    [XP3_FN_ERROR_2] = xp3FnError,
    [XP3_FN_ERROR_3] = xp3FnError,
    [XP3_FN_TRACE_1] = xp3FnTrace,
    [XP3_FN_TRACE_2] = xp3FnTrace,
    /* Numbers (4) */
    [XP3_FN_NUMBER_0] = xp3FnNumber,
    [XP3_FN_NUMBER_1] = xp3FnNumber,
    [XP3_FN_ABS_1] = xp3FnAbs,
    [XP3_FN_CEILING_1] = xp3FnCeiling,
    [XP3_FN_FLOOR_1] = xp3FnFloor,
    [XP3_FN_ROUND_1] = xp3FnRound,
    [XP3_FN_ROUND_2] = xp3FnRound,
    [XP3_FN_ROUND_HALF_TO_EVEN_1] = xp3FnRoundHalfToEven,
    [XP3_FN_ROUND_HALF_TO_EVEN_2] = xp3FnRoundHalfToEven,
    /* Formatting integers (4.6) and numbers (4.7) */
    [XP3_FN_FORMAT_INTEGER_2] = xp3FnFormatInteger,
    [XP3_FN_FORMAT_INTEGER_3] = xp3FnFormatInteger,
    [XP3_FN_FORMAT_NUMBER_2] = xp3FnFormatNumber,
    [XP3_FN_FORMAT_NUMBER_3] = xp3FnFormatNumber,
    /* Trigonometric and exponential functions (4.8) */
    [XP3_FN_MATH_PI_0] = xp3MathPi,
    [XP3_FN_MATH_EXP_1] = xp3MathExp,
    [XP3_FN_MATH_EXP10_1] = xp3MathExp10,
    [XP3_FN_MATH_LOG_1] = xp3MathLog,
    [XP3_FN_MATH_LOG10_1] = xp3MathLog10,
    [XP3_FN_MATH_POW_2] = xp3MathPow,
    [XP3_FN_MATH_SQRT_1] = xp3MathSqrt,
    [XP3_FN_MATH_SIN_1] = xp3MathSin,
    [XP3_FN_MATH_COS_1] = xp3MathCos,
    [XP3_FN_MATH_TAN_1] = xp3MathTan,
    [XP3_FN_MATH_ASIN_1] = xp3MathAsin,
    [XP3_FN_MATH_ACOS_1] = xp3MathAcos,
    [XP3_FN_MATH_ATAN_1] = xp3MathAtan,
    [XP3_FN_MATH_ATAN2_2] = xp3MathAtan2,
    /* Random numbers (4.9) */
    [XP3_FN_RANDOM_NUMBER_GENERATOR_0] = xp3FnRandomNumberGenerator,
    [XP3_FN_RANDOM_NUMBER_GENERATOR_1] = xp3FnRandomNumberGenerator,
    /* Strings (5) */
    [XP3_FN_CODEPOINTS_TO_STRING_1] = xp3FnCodepointsToString,
    [XP3_FN_STRING_TO_CODEPOINTS_1] = xp3FnStringToCodepoints,
    [XP3_FN_COMPARE_2] = xp3FnCompare,
    [XP3_FN_COMPARE_3] = xp3FnCompare,
    [XP3_FN_CODEPOINT_EQUAL_2] = xp3FnCodepointEqual,
    [XP3_FN_COLLATION_KEY_1] = xp3FnCollationKey,
    [XP3_FN_COLLATION_KEY_2] = xp3FnCollationKey,
    [XP3_FN_CONTAINS_TOKEN_2] = xp3FnContainsToken,
    [XP3_FN_CONTAINS_TOKEN_3] = xp3FnContainsToken,
    [XP3_FN_CONCAT_2] = xp3FnConcat,
    [XP3_FN_STRING_JOIN_1] = xp3FnStringJoin,
    [XP3_FN_STRING_JOIN_2] = xp3FnStringJoin,
    [XP3_FN_SUBSTRING_2] = xp3FnSubstring,
    [XP3_FN_SUBSTRING_3] = xp3FnSubstring,
    [XP3_FN_STRING_LENGTH_0] = xp3FnStringLength,
    [XP3_FN_STRING_LENGTH_1] = xp3FnStringLength,
    [XP3_FN_NORMALIZE_SPACE_0] = xp3FnNormalizeSpace,
    [XP3_FN_NORMALIZE_SPACE_1] = xp3FnNormalizeSpace,
    [XP3_FN_NORMALIZE_UNICODE_1] = xp3FnNormalizeUnicode,
    [XP3_FN_NORMALIZE_UNICODE_2] = xp3FnNormalizeUnicode,
    [XP3_FN_UPPER_CASE_1] = xp3FnUpperCase,
    [XP3_FN_LOWER_CASE_1] = xp3FnLowerCase,
    [XP3_FN_TRANSLATE_3] = xp3FnTranslate,
    [XP3_FN_CONTAINS_2] = xp3FnContains,
    [XP3_FN_CONTAINS_3] = xp3FnContains,
    [XP3_FN_STARTS_WITH_2] = xp3FnStartsWith,
    [XP3_FN_STARTS_WITH_3] = xp3FnStartsWith,
    [XP3_FN_ENDS_WITH_2] = xp3FnEndsWith,
    [XP3_FN_ENDS_WITH_3] = xp3FnEndsWith,
    [XP3_FN_SUBSTRING_BEFORE_2] = xp3FnSubstringBefore,
    [XP3_FN_SUBSTRING_BEFORE_3] = xp3FnSubstringBefore,
    [XP3_FN_SUBSTRING_AFTER_2] = xp3FnSubstringAfter,
    [XP3_FN_SUBSTRING_AFTER_3] = xp3FnSubstringAfter,
    [XP3_FN_TOKENIZE_1] = xp3FnTokenize,
    /* Regular expressions (5.6) */
    [XP3_FN_MATCHES_2] = xp3FnMatches,
    [XP3_FN_MATCHES_3] = xp3FnMatches,
    [XP3_FN_REPLACE_3] = xp3FnReplace,
    [XP3_FN_REPLACE_4] = xp3FnReplace,
    [XP3_FN_TOKENIZE_2] = xp3FnTokenizeRegex,
    [XP3_FN_TOKENIZE_3] = xp3FnTokenizeRegex,
    [XP3_FN_ANALYZE_STRING_2] = xp3FnAnalyzeString,
    [XP3_FN_ANALYZE_STRING_3] = xp3FnAnalyzeString,
    /* URIs (6) */
    [XP3_FN_RESOLVE_URI_1] = xp3FnResolveUri,
    [XP3_FN_RESOLVE_URI_2] = xp3FnResolveUri,
    [XP3_FN_ENCODE_FOR_URI_1] = xp3FnEncodeForUri,
    [XP3_FN_IRI_TO_URI_1] = xp3FnIriToUri,
    [XP3_FN_ESCAPE_HTML_URI_1] = xp3FnEscapeHtmlUri,
    /* Booleans (7) */
    [XP3_FN_TRUE_0] = xp3FnTrue,
    [XP3_FN_FALSE_0] = xp3FnFalse,
    [XP3_FN_BOOLEAN_1] = xp3FnBoolean,
    [XP3_FN_NOT_1] = xp3FnNot,
    /* Components of durations (8.3) */
    [XP3_FN_YEARS_FROM_DURATION_1] = xp3FnYearsFromDuration,
    [XP3_FN_MONTHS_FROM_DURATION_1] = xp3FnMonthsFromDuration,
    [XP3_FN_DAYS_FROM_DURATION_1] = xp3FnDaysFromDuration,
    [XP3_FN_HOURS_FROM_DURATION_1] = xp3FnHoursFromDuration,
    [XP3_FN_MINUTES_FROM_DURATION_1] = xp3FnMinutesFromDuration,
    [XP3_FN_SECONDS_FROM_DURATION_1] = xp3FnSecondsFromDuration,
    /* Constructing a dateTime (9.3) */
    [XP3_FN_DATETIME_2] = xp3FnDateTime,
    /* Components of dates and times (9.5) */
    [XP3_FN_YEAR_FROM_DATETIME_1] = xp3FnYearFrom,
    [XP3_FN_MONTH_FROM_DATETIME_1] = xp3FnMonthFrom,
    [XP3_FN_DAY_FROM_DATETIME_1] = xp3FnDayFrom,
    [XP3_FN_HOURS_FROM_DATETIME_1] = xp3FnHoursFrom,
    [XP3_FN_MINUTES_FROM_DATETIME_1] = xp3FnMinutesFrom,
    [XP3_FN_SECONDS_FROM_DATETIME_1] = xp3FnSecondsFrom,
    [XP3_FN_TIMEZONE_FROM_DATETIME_1] = xp3FnTimezoneFrom,
    [XP3_FN_YEAR_FROM_DATE_1] = xp3FnYearFrom,
    [XP3_FN_MONTH_FROM_DATE_1] = xp3FnMonthFrom,
    [XP3_FN_DAY_FROM_DATE_1] = xp3FnDayFrom,
    [XP3_FN_TIMEZONE_FROM_DATE_1] = xp3FnTimezoneFrom,
    [XP3_FN_HOURS_FROM_TIME_1] = xp3FnHoursFrom,
    [XP3_FN_MINUTES_FROM_TIME_1] = xp3FnMinutesFrom,
    [XP3_FN_SECONDS_FROM_TIME_1] = xp3FnSecondsFrom,
    [XP3_FN_TIMEZONE_FROM_TIME_1] = xp3FnTimezoneFrom,
    /* Adjusting to a timezone (9.6) */
    [XP3_FN_ADJUST_DATETIME_TO_TIMEZONE_1] = xp3FnAdjustDateTimeToTimezone,
    [XP3_FN_ADJUST_DATETIME_TO_TIMEZONE_2] = xp3FnAdjustDateTimeToTimezone,
    [XP3_FN_ADJUST_DATE_TO_TIMEZONE_1] = xp3FnAdjustDateToTimezone,
    [XP3_FN_ADJUST_DATE_TO_TIMEZONE_2] = xp3FnAdjustDateToTimezone,
    [XP3_FN_ADJUST_TIME_TO_TIMEZONE_1] = xp3FnAdjustTimeToTimezone,
    [XP3_FN_ADJUST_TIME_TO_TIMEZONE_2] = xp3FnAdjustTimeToTimezone,
    /* Formatting dates and times (9.8) */
    [XP3_FN_FORMAT_DATETIME_2] = xp3FnFormatDateTime,
    [XP3_FN_FORMAT_DATETIME_5] = xp3FnFormatDateTime,
    [XP3_FN_FORMAT_DATE_2] = xp3FnFormatDate,
    [XP3_FN_FORMAT_DATE_5] = xp3FnFormatDate,
    [XP3_FN_FORMAT_TIME_2] = xp3FnFormatTime,
    [XP3_FN_FORMAT_TIME_5] = xp3FnFormatTime,
    /* Parsing dates (9.9) */
    [XP3_FN_PARSE_IETF_DATE_1] = xp3FnParseIetfDate,
    /* QNames (10.1 and 10.2) */
    [XP3_FN_RESOLVE_QNAME_2] = xp3FnResolveQName,
    [XP3_FN_QNAME_2] = xp3FnQName,
    [XP3_FN_PREFIX_FROM_QNAME_1] = xp3FnPrefixFromQName,
    [XP3_FN_LOCAL_NAME_FROM_QNAME_1] = xp3FnLocalNameFromQName,
    [XP3_FN_NAMESPACE_URI_FROM_QNAME_1] = xp3FnNamespaceUriFromQName,
    /* Namespaces of elements (10.2) */
    [XP3_FN_NAMESPACE_URI_FOR_PREFIX_2] = xp3FnNamespaceUriForPrefix,
    [XP3_FN_IN_SCOPE_PREFIXES_1] = xp3FnInScopePrefixes,
    /* Functions on nodes (13) */
    [XP3_FN_NAME_0] = xp3FnName,
    [XP3_FN_NAME_1] = xp3FnName,
    [XP3_FN_LOCAL_NAME_0] = xp3FnLocalName,
    [XP3_FN_LOCAL_NAME_1] = xp3FnLocalName,
    [XP3_FN_NAMESPACE_URI_0] = xp3FnNamespaceUri,
    [XP3_FN_NAMESPACE_URI_1] = xp3FnNamespaceUri,
    [XP3_FN_LANG_1] = xp3FnLang,
    [XP3_FN_LANG_2] = xp3FnLang,
    [XP3_FN_ROOT_0] = xp3FnRoot,
    [XP3_FN_ROOT_1] = xp3FnRoot,
    [XP3_FN_PATH_0] = xp3FnPath,
    [XP3_FN_PATH_1] = xp3FnPath,
    [XP3_FN_HAS_CHILDREN_0] = xp3FnHasChildren,
    [XP3_FN_HAS_CHILDREN_1] = xp3FnHasChildren,
    [XP3_FN_INNERMOST_1] = xp3FnInnermost,
    [XP3_FN_OUTERMOST_1] = xp3FnOutermost,
    /* Sequences (14) */
    [XP3_FN_EMPTY_1] = xp3FnEmpty,
    [XP3_FN_EXISTS_1] = xp3FnExists,
    [XP3_FN_HEAD_1] = xp3FnHead,
    [XP3_FN_TAIL_1] = xp3FnTail,
    [XP3_FN_INSERT_BEFORE_3] = xp3FnInsertBefore,
    [XP3_FN_REMOVE_2] = xp3FnRemove,
    [XP3_FN_REVERSE_1] = xp3FnReverse,
    [XP3_FN_UNORDERED_1] = xp3FnUnordered,
    [XP3_FN_SUBSEQUENCE_2] = xp3FnSubsequence,
    [XP3_FN_SUBSEQUENCE_3] = xp3FnSubsequence,
    [XP3_FN_DISTINCT_VALUES_1] = xp3FnDistinctValues,
    [XP3_FN_DISTINCT_VALUES_2] = xp3FnDistinctValues,
    [XP3_FN_INDEX_OF_2] = xp3FnIndexOf,
    [XP3_FN_INDEX_OF_3] = xp3FnIndexOf,
    [XP3_FN_DEEP_EQUAL_2] = xp3FnDeepEqual,
    [XP3_FN_DEEP_EQUAL_3] = xp3FnDeepEqual,
    [XP3_FN_ZERO_OR_ONE_1] = xp3FnZeroOrOne,
    [XP3_FN_ONE_OR_MORE_1] = xp3FnOneOrMore,
    [XP3_FN_EXACTLY_ONE_1] = xp3FnExactlyOne,
    [XP3_FN_COUNT_1] = xp3FnCount,
    [XP3_FN_SUM_1] = xp3FnSum,
    [XP3_FN_SUM_2] = xp3FnSum,
    [XP3_FN_AVG_1] = xp3FnAvg,
    [XP3_FN_MIN_1] = xp3FnMin,
    [XP3_FN_MIN_2] = xp3FnMin,
    [XP3_FN_MAX_1] = xp3FnMax,
    [XP3_FN_MAX_2] = xp3FnMax,
    /* Node identifiers (14.5) */
    [XP3_FN_ID_1] = xp3FnId,
    [XP3_FN_ID_2] = xp3FnId,
    [XP3_FN_ELEMENT_WITH_ID_1] = xp3FnId,
    [XP3_FN_ELEMENT_WITH_ID_2] = xp3FnId,
    [XP3_FN_IDREF_1] = xp3FnIdref,
    [XP3_FN_IDREF_2] = xp3FnIdref,
    [XP3_FN_GENERATE_ID_0] = xp3FnGenerateId,
    [XP3_FN_GENERATE_ID_1] = xp3FnGenerateId,
    /* External information (14.6) */
    [XP3_FN_DOC_1] = xp3FnDoc,
    [XP3_FN_DOC_AVAILABLE_1] = xp3FnDocAvailable,
    [XP3_FN_COLLECTION_0] = xp3FnCollection,
    [XP3_FN_COLLECTION_1] = xp3FnCollection,
    [XP3_FN_URI_COLLECTION_0] = xp3FnCollection,
    [XP3_FN_URI_COLLECTION_1] = xp3FnCollection,
    [XP3_FN_UNPARSED_TEXT_1] = xp3FnUnparsedText,
    [XP3_FN_UNPARSED_TEXT_2] = xp3FnUnparsedText,
    [XP3_FN_UNPARSED_TEXT_LINES_1] = xp3FnUnparsedTextLines,
    [XP3_FN_UNPARSED_TEXT_LINES_2] = xp3FnUnparsedTextLines,
    [XP3_FN_UNPARSED_TEXT_AVAILABLE_1] = xp3FnUnparsedTextAvailable,
    [XP3_FN_UNPARSED_TEXT_AVAILABLE_2] = xp3FnUnparsedTextAvailable,
    [XP3_FN_ENVIRONMENT_VARIABLE_1] = xp3FnEnvironmentVariable,
    [XP3_FN_AVAILABLE_ENVIRONMENT_VARIABLES_0] =
        xp3FnAvailableEnvironmentVariables,
    /* Parsing (14.7) */
    [XP3_FN_PARSE_XML_1] = xp3FnParseXml,
    [XP3_FN_PARSE_XML_FRAGMENT_1] = xp3FnParseXmlFragment,
    /* Context functions (15) */
    [XP3_FN_POSITION_0] = xp3FnPosition,
    [XP3_FN_LAST_0] = xp3FnLast,
    [XP3_FN_CURRENT_DATETIME_0] = xp3FnCurrentDateTime,
    [XP3_FN_CURRENT_DATE_0] = xp3FnCurrentDate,
    [XP3_FN_CURRENT_TIME_0] = xp3FnCurrentTime,
    [XP3_FN_IMPLICIT_TIMEZONE_0] = xp3FnImplicitTimezone,
    [XP3_FN_DEFAULT_COLLATION_0] = xp3FnDefaultCollation,
    [XP3_FN_DEFAULT_LANGUAGE_0] = xp3FnDefaultLanguage,
    [XP3_FN_STATIC_BASE_URI_0] = xp3FnStaticBaseUri,
    /* Functions on functions (16.1) */
    [XP3_FN_FUNCTION_LOOKUP_2] = xp3FnFunctionLookup,
    [XP3_FN_FUNCTION_NAME_1] = xp3FnFunctionName,
    [XP3_FN_FUNCTION_ARITY_1] = xp3FnFunctionArity,
    /* Higher-order functions (16.2) */
    [XP3_FN_FOR_EACH_2] = xp3FnForEach,
    [XP3_FN_FILTER_2] = xp3FnFilter,
    [XP3_FN_FOLD_LEFT_3] = xp3FnFoldLeft,
    [XP3_FN_FOLD_RIGHT_3] = xp3FnFoldRight,
    [XP3_FN_FOR_EACH_PAIR_3] = xp3FnForEachPair,
    [XP3_FN_SORT_1] = xp3FnSort,
    [XP3_FN_SORT_2] = xp3FnSort,
    [XP3_FN_SORT_3] = xp3FnSort,
    [XP3_FN_APPLY_2] = xp3FnApply,
    /* Maps (17.1) */
    [XP3_FN_MAP_MERGE_1] = xp3FnMapMerge,
    [XP3_FN_MAP_MERGE_2] = xp3FnMapMerge,
    [XP3_FN_MAP_SIZE_1] = xp3FnMapSize,
    [XP3_FN_MAP_KEYS_1] = xp3FnMapKeys,
    [XP3_FN_MAP_CONTAINS_2] = xp3FnMapContains,
    [XP3_FN_MAP_GET_2] = xp3FnMapGet,
    [XP3_FN_MAP_FIND_2] = xp3FnMapFind,
    [XP3_FN_MAP_PUT_3] = xp3FnMapPut,
    [XP3_FN_MAP_ENTRY_2] = xp3FnMapEntry,
    [XP3_FN_MAP_REMOVE_2] = xp3FnMapRemove,
    [XP3_FN_MAP_FOR_EACH_2] = xp3FnMapForEach,
    /* Arrays (17.3) */
    [XP3_FN_ARRAY_SIZE_1] = xp3FnArraySize,
    [XP3_FN_ARRAY_GET_2] = xp3FnArrayGet,
    [XP3_FN_ARRAY_PUT_3] = xp3FnArrayPut,
    [XP3_FN_ARRAY_APPEND_2] = xp3FnArrayAppend,
    [XP3_FN_ARRAY_SUBARRAY_2] = xp3FnArraySubarray,
    [XP3_FN_ARRAY_SUBARRAY_3] = xp3FnArraySubarray,
    [XP3_FN_ARRAY_REMOVE_2] = xp3FnArrayRemove,
    [XP3_FN_ARRAY_INSERT_BEFORE_3] = xp3FnArrayInsertBefore,
    [XP3_FN_ARRAY_HEAD_1] = xp3FnArrayHead,
    [XP3_FN_ARRAY_TAIL_1] = xp3FnArrayTail,
    [XP3_FN_ARRAY_REVERSE_1] = xp3FnArrayReverse,
    [XP3_FN_ARRAY_JOIN_1] = xp3FnArrayJoin,
    [XP3_FN_ARRAY_FOR_EACH_2] = xp3FnArrayForEach,
    [XP3_FN_ARRAY_FILTER_2] = xp3FnArrayFilter,
    [XP3_FN_ARRAY_FOLD_LEFT_3] = xp3FnArrayFoldLeft,
    [XP3_FN_ARRAY_FOLD_RIGHT_3] = xp3FnArrayFoldRight,
    [XP3_FN_ARRAY_FOR_EACH_PAIR_3] = xp3FnArrayForEachPair,
    [XP3_FN_ARRAY_SORT_1] = xp3FnArraySort,
    [XP3_FN_ARRAY_SORT_2] = xp3FnArraySort,
    [XP3_FN_ARRAY_SORT_3] = xp3FnArraySort,
    [XP3_FN_ARRAY_FLATTEN_1] = xp3FnArrayFlatten,
    /* JSON (17.5) */
    [XP3_FN_PARSE_JSON_1] = xp3FnParseJson,
    [XP3_FN_PARSE_JSON_2] = xp3FnParseJson,
    [XP3_FN_JSON_DOC_1] = xp3FnJsonDoc,
    [XP3_FN_JSON_DOC_2] = xp3FnJsonDoc,
    [XP3_FN_JSON_TO_XML_1] = xp3FnJsonToXml,
    [XP3_FN_JSON_TO_XML_2] = xp3FnJsonToXml,
    [XP3_FN_XML_TO_JSON_1] = xp3FnXmlToJson,
    [XP3_FN_XML_TO_JSON_2] = xp3FnXmlToJson
};

/*
 * The hidden functions, indexed by xp3HiddenFunc: the next and permute
 * functions of fn:random-number-generator (D106), with the state of
 * the generator, eight bytes, as their first parameter. Partial
 * application fixes it, so the items they become have the signatures
 * F&O 3.1, 4.9.1 gives: () as map(xs:string, item()), which the table's
 * types keep as map(*) and xp3FuncResultTest() gives in full, and
 * (item()*) as item()*.
 */
static const xp3FuncType xp3HiddenParams[] = {
    { XP3_AST_ATOMIC_TYPE, XP3_TYPE_HEX_BINARY, XP3_OCC_ONE },
    { XP3_AST_ANY_ITEM_TYPE, 0, XP3_OCC_ZERO_OR_MORE }
};

static const xp3FuncInfo xp3HiddenFunctions[] = {
    { XP3_FUNC_NS_FN, "random-number-generator next", 1, XP3_XPATH_31,
      XP3_FUNC_HIDDEN | XP3_FUNC_HIGHER_ORDER,
      "next($state as xs:hexBinary) as map(xs:string, item())",
      { XP3_AST_MAP_TEST, 0, XP3_OCC_ONE },
      xp3HiddenParams },
    { XP3_FUNC_NS_FN, "random-number-generator permute", 2, XP3_XPATH_31,
      XP3_FUNC_HIDDEN,
      "permute($state as xs:hexBinary, $arg as item()*) as item()*",
      { XP3_AST_ANY_ITEM_TYPE, 0, XP3_OCC_ZERO_OR_MORE },
      xp3HiddenParams }
};

static const xp3FuncImpl xp3HiddenImpls[] = {
    xp3FnRandomNext,
    xp3FnRandomPermute
};

/* Indexed by xp3FuncNamespace */
static const char *const xp3FuncNamespaces[] = {
    XP3_NS_FN,
    XP3_NS_MATH,
    XP3_NS_MAP,
    XP3_NS_ARRAY
};

/*
 * Find the namespace of a URI. Returns -1 if no built-in function has
 * that namespace.
 */
static int
xp3FuncFindNamespace(const xmlChar *uri) {
    size_t i;

    if (uri == NULL)
        return(-1);
    for (i = 0; i < XP3_TABLE_SIZE(xp3FuncNamespaces); i++) {
        if (xmlStrEqual(uri, BAD_CAST xp3FuncNamespaces[i]))
            return((int) i);
    }
    return(-1);
}

/*
 * Find the first entry of a name with a binary search, as the table is
 * sorted by namespace, then name, then arity. Returns its index, or -1
 * if the name is not in the table.
 */
static int
xp3FuncFindName(int ns, const xmlChar *localName) {
    int low = 0;
    int high = (int) XP3_TABLE_SIZE(xp3Functions);

    while (low < high) {
        int mid = low + (high - low) / 2;
        const xp3FuncInfo *info = &xp3Functions[mid];
        int cmp;

        if ((int) info->ns != ns)
            cmp = ((int) info->ns < ns) ? -1 : 1;
        else
            cmp = strcmp(info->name, (const char *) localName);
        if (cmp < 0)
            low = mid + 1;
        else
            high = mid;
    }
    if ((low < (int) XP3_TABLE_SIZE(xp3Functions)) &&
        ((int) xp3Functions[low].ns == ns) &&
        (strcmp(xp3Functions[low].name, (const char *) localName) == 0))
        return(low);
    return(-1);
}

/**
 * Find the built-in function with a name and arity, as static analysis
 * does for a function call or a named function reference such as
 * fn:substring#2.
 *
 * The parser marks an arity that does not fit in an int with
 * XP3_ARITY_OVERFLOW, which is negative. The caller reports it as
 * FOAR0002 before looking the function up; here it only finds nothing.
 *
 * @param uri        namespace URI of the name
 * @param localName  local name
 * @param arity      number of arguments, at least 0
 * @param level      language level of the static context
 * @returns the signature, or NULL if the function does not exist with
 *          that arity at that level
 */
const xp3FuncInfo *
xp3FuncLookup(const xmlChar *uri, const xmlChar *localName, int arity,
              xp3LanguageLevel level) {
    int ns = xp3FuncFindNamespace(uri);
    int i;

    if ((ns < 0) || (localName == NULL) || (arity < 0))
        return(NULL);
    i = xp3FuncFindName(ns, localName);
    if (i < 0)
        return(NULL);
    for (; (i < (int) XP3_TABLE_SIZE(xp3Functions)) &&
           ((int) xp3Functions[i].ns == ns) &&
           (strcmp(xp3Functions[i].name, (const char *) localName) == 0);
         i++) {
        const xp3FuncInfo *info = &xp3Functions[i];

        if (info->level > level)
            continue;
        if ((info->arity == arity) ||
            ((info->flags & XP3_FUNC_VARIADIC) && (arity > info->arity)))
            return(info);
    }
    return(NULL);
}

/**
 * Whether a built-in function with a name exists at a language level,
 * with any arity. Static analysis uses it to tell "unknown function"
 * from "wrong number of arguments" in XPST0017 messages.
 *
 * @param uri        namespace URI of the name
 * @param localName  local name
 * @param level      language level of the static context
 * @returns 1 if it exists, otherwise 0
 */
int
xp3FuncNameExists(const xmlChar *uri, const xmlChar *localName,
                  xp3LanguageLevel level) {
    int ns = xp3FuncFindNamespace(uri);
    int i;

    if ((ns < 0) || (localName == NULL))
        return(0);
    i = xp3FuncFindName(ns, localName);
    if (i < 0)
        return(0);
    for (; (i < (int) XP3_TABLE_SIZE(xp3Functions)) &&
           ((int) xp3Functions[i].ns == ns) &&
           (strcmp(xp3Functions[i].name, (const char *) localName) == 0);
         i++) {
        if (xp3Functions[i].level <= level)
            return(1);
    }
    return(0);
}

/**
 * Get the URI of a function namespace.
 *
 * @param ns  the namespace
 * @returns the URI, or NULL for an invalid namespace
 */
const xmlChar *
xp3FuncNamespaceUri(xp3FuncNamespace ns) {
    if ((unsigned) ns >= XP3_TABLE_SIZE(xp3FuncNamespaces))
        return(NULL);
    return(BAD_CAST xp3FuncNamespaces[ns]);
}

/**
 * Get the implementation of a signature.
 *
 * @param info  the signature, an entry of the table
 * @returns the implementation, or NULL if the function is not
 *          implemented yet
 */
xp3FuncImpl
xp3FuncImplementation(const xp3FuncInfo *info) {
    if (info->flags & XP3_FUNC_HIDDEN)
        return(xp3HiddenImpls[info - xp3HiddenFunctions]);
    /* The ids are in the order of the table */
    return(xp3FuncImpls[info - xp3Functions]);
}

/**
 * Get a hidden function: one the library makes function items of, but
 * that isn't in the table, so that no name and no call of
 * fn:function-lookup reaches it.
 *
 * @param id  the function
 * @returns its signature, with XP3_FUNC_HIDDEN
 */
const xp3FuncInfo *
xp3FuncHidden(xp3HiddenFunc id) {
    return(&xp3HiddenFunctions[id]);
}

/* The id of a signature, or -1 for an extension or a hidden function */
static int
signatureId(const xp3FuncInfo *info) {
    if (info->flags & (XP3_FUNC_EXTENSION | XP3_FUNC_HIDDEN))
        return(-1);
    /* The ids are in the order of the table */
    return((int) (info - xp3Functions));
}

/**
 * Whether calls of a function are never folded, although its
 * properties would allow it: fn:trace, which F&O 3.1, 3.2.1 calls
 * deterministic and context-independent, but whose trace function the
 * application expects to be called on every evaluation.
 *
 * @param info  the signature
 * @returns 1 or 0
 */
int
xp3FuncNeverFolded(const xp3FuncInfo *info) {
    int id = signatureId(info);

    return((id == XP3_FN_TRACE_1) || (id == XP3_FN_TRACE_2));
}

/**
 * Whether calls of a function need the statically known namespaces
 * when they are evaluated: fn:format-date, fn:format-time and
 * fn:format-dateTime with five arguments resolve the prefix of a
 * calendar name with them (F&O 3.1, 9.8.4.8), and fn:format-number#3
 * that of a decimal format (4.7.2). Static analysis then keeps a copy
 * in the compiled expression, as for casts to xs:QName.
 * fn:function-lookup can find any of them, and the constructor
 * function xs:QName, so it needs them too.
 *
 * @param info  the signature
 * @returns 1 or 0
 */
int
xp3FuncNeedsNamespaces(const xp3FuncInfo *info) {
    int id = signatureId(info);

    return((id == XP3_FN_FORMAT_DATE_5) || (id == XP3_FN_FORMAT_TIME_5) ||
           (id == XP3_FN_FORMAT_DATETIME_5) ||
           (id == XP3_FN_FORMAT_NUMBER_3) ||
           (id == XP3_FN_FUNCTION_LOOKUP_2));
}

/**
 * Whether calls of a function need the decimal formats of the static
 * context when they are evaluated: fn:format-number (F&O 3.1, 4.7),
 * and fn:function-lookup, which can find it. Static analysis then
 * keeps a copy in the compiled expression.
 *
 * @param info  the signature
 * @returns 1 or 0
 */
int
xp3FuncNeedsDecimalFormats(const xp3FuncInfo *info) {
    int id = signatureId(info);

    return((id == XP3_FN_FORMAT_NUMBER_2) || (id == XP3_FN_FORMAT_NUMBER_3) ||
           (id == XP3_FN_FUNCTION_LOOKUP_2));
}

/**
 * Whether calls of a function need the extension functions of the
 * static context when they are evaluated: fn:function-lookup (F&O
 * 3.1, 16.1.1), which can find any of them. Static analysis then
 * keeps a copy of all of them in the compiled expression.
 *
 * @param info  the signature
 * @returns 1 or 0
 */
int
xp3FuncNeedsExtensions(const xp3FuncInfo *info) {
    return(signatureId(info) == XP3_FN_FUNCTION_LOOKUP_2);
}

/*
 * The item type map(xs:string, item()), as the parser and static
 * analysis would leave it in a tree: a typed MAP_TEST whose children
 * are the key type, with its type as op, and the value type. The nodes
 * are const, so the library keeps no mutable global state; the casts
 * only fill the links of a node, which nothing writes through.
 */
static const xp3AstNode xp3AnyItemNode = {
    .kind = XP3_AST_ANY_ITEM_TYPE
};

static const xp3AstNode xp3OneItemNode = {
    .kind = XP3_AST_SEQUENCE_TYPE,
    .op = XP3_OCC_ONE,
    .first = (xp3AstNode *) &xp3AnyItemNode,
    .last = (xp3AstNode *) &xp3AnyItemNode
};

static const xp3AstNode xp3StringKeyNode = {
    .kind = XP3_AST_ATOMIC_TYPE,
    .op = XP3_TYPE_STRING,
    .text = (const xmlChar *) "string",
    .uri = (const xmlChar *) XP3_NS_XS,
    .next = (xp3AstNode *) &xp3OneItemNode
};

static const xp3AstNode xp3StringItemMapNode = {
    .kind = XP3_AST_MAP_TEST,
    .op = 1,
    .first = (xp3AstNode *) &xp3StringKeyNode,
    .last = (xp3AstNode *) &xp3OneItemNode
};

/**
 * Get the result type of a signature in full where the table keeps
 * only its kind: map(xs:string, item()) for fn:random-number-generator
 * (F&O 3.1, 4.9.1) and its hidden next function. They are the only
 * signatures of F&O 3.1 with a typed map or array test, which
 * function tests compare (XPath 3.1, 2.5.6.2), so that the result of
 * random-number-generator#0 is an instance of
 * function() as map(xs:string, item()).
 *
 * @param info  the signature
 * @returns the item type, a node that is never freed, or NULL if the
 *          table's type is the whole type
 */
const xp3AstNode *
xp3FuncResultTest(const xp3FuncInfo *info) {
    int id = signatureId(info);

    if ((id == XP3_FN_RANDOM_NUMBER_GENERATOR_0) ||
        (id == XP3_FN_RANDOM_NUMBER_GENERATOR_1) ||
        (info == xp3FuncHidden(XP3_HIDDEN_RANDOM_NEXT)))
        return(&xp3StringItemMapNode);
    return(NULL);
}

/**
 * Get the number of signatures in the table.
 *
 * @returns the number of entries
 */
size_t
xp3FuncCount(void) {
    return(XP3_TABLE_SIZE(xp3Functions));
}

/**
 * Get a signature by its position in the table, for example to list
 * all built-in functions.
 *
 * @param index  position, from 0 to xp3FuncCount() - 1
 * @returns the signature, or NULL if index is out of range
 */
const xp3FuncInfo *
xp3FuncAt(size_t index) {
    if (index >= XP3_TABLE_SIZE(xp3Functions))
        return(NULL);
    return(&xp3Functions[index]);
}
