/**
 * @file
 *
 * @brief XPath 3.1 for libxml2 documents
 *
 * Public interface of libxpath3: compiling and evaluating XPath
 * expressions on libxml2 documents.
 *
 * @copyright Copyright (C) 2026 Antonio Nešić (nesic.antonio@gmail.com).
 * See COPYING for the status of this software.
 *
 * @author Antonio Nešić (nesic.antonio@gmail.com)
 */

#ifndef XP3_XPATH3_H
#define XP3_XPATH3_H

#include <limits.h>
#include <stddef.h>
#include <stdint.h>

#include <libxpath3/xp3version.h>
#include <libxml/tree.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Marks a function as part of the public API.
 *
 * The library is built with hidden symbol visibility, so only functions
 * marked with this macro are exported. On Windows, code that links the
 * static library must define XP3_STATIC; the Cflags of libxpath3.pc and
 * CMake's xpath3 target define it for a static build.
 */
#if defined(_WIN32) && !defined(XP3_STATIC)
  #ifdef IN_LIBXPATH3
    #define XP3PUBFUN __declspec(dllexport)
  #else
    #define XP3PUBFUN __declspec(dllimport)
  #endif
#elif defined(__GNUC__) && defined(IN_LIBXPATH3)
  #define XP3PUBFUN __attribute__((visibility("default")))
#else
  #define XP3PUBFUN
#endif

typedef struct _xp3Error xp3Error;
typedef struct _xp3StaticContext xp3StaticContext;
typedef struct _xp3Expr xp3Expr;
typedef struct _xp3DynamicContext xp3DynamicContext;

/**
 * A sequence of items, the value of every XPath expression. Sequences
 * are immutable and reference counted: one reference never belongs to
 * more than one thread at a time.
 *
 * A node of the application's documents is borrowed: the document must
 * outlive every sequence that holds the node. A node of a tree that
 * fn:analyze-string, fn:json-to-xml, fn:parse-xml or
 * fn:parse-xml-fragment built is held instead: its tree outlives the
 * expression and the dynamic context, and is freed with the last
 * sequence that holds one of its nodes, those of xp3NewNodeSequence()
 * and xp3SequenceRef() included. Such a tree must be neither changed
 * nor freed by the application.
 */
typedef struct _xp3Value xp3Sequence;

/**
 * Kinds of items in a sequence.
 */
typedef enum {
    /** a node of a libxml2 document */
    XP3_ITEM_NODE = 0,
    /** an atomic value, such as a string or a number */
    XP3_ITEM_ATOMIC,
    /** a function item */
    XP3_ITEM_FUNCTION,
    /** a map, read with xp3SequenceMapSize(), xp3SequenceMapKeys()
     * and xp3SequenceMapGet(), and made with xp3NewMapSequence() */
    XP3_ITEM_MAP,
    /** an array, read with xp3SequenceArraySize() and
     * xp3SequenceArrayMember(), and made with xp3NewArraySequence() */
    XP3_ITEM_ARRAY
} xp3ItemKind;

/**
 * Built-in atomic types of XML Schema 1.1 and XDM 3.1, all in the
 * namespace http://www.w3.org/2001/XMLSchema, each after the type it
 * derives from. The values never change; new types are only appended.
 */
typedef enum {
    /** xs:anyAtomicType, the root of all atomic types */
    XP3_TYPE_ANY_ATOMIC = 0,
    /** xs:untypedAtomic, derived from xs:anyAtomicType */
    XP3_TYPE_UNTYPED_ATOMIC = 1,
    /** xs:string, derived from xs:anyAtomicType */
    XP3_TYPE_STRING = 2,
    /** xs:normalizedString, derived from xs:string */
    XP3_TYPE_NORMALIZED_STRING = 3,
    /** xs:token, derived from xs:normalizedString */
    XP3_TYPE_TOKEN = 4,
    /** xs:language, derived from xs:token */
    XP3_TYPE_LANGUAGE = 5,
    /** xs:NMTOKEN, derived from xs:token */
    XP3_TYPE_NMTOKEN = 6,
    /** xs:Name, derived from xs:token */
    XP3_TYPE_NAME = 7,
    /** xs:NCName, derived from xs:Name */
    XP3_TYPE_NCNAME = 8,
    /** xs:ID, derived from xs:NCName */
    XP3_TYPE_ID = 9,
    /** xs:IDREF, derived from xs:NCName */
    XP3_TYPE_IDREF = 10,
    /** xs:ENTITY, derived from xs:NCName */
    XP3_TYPE_ENTITY = 11,
    /** xs:boolean, derived from xs:anyAtomicType */
    XP3_TYPE_BOOLEAN = 12,
    /** xs:decimal, derived from xs:anyAtomicType */
    XP3_TYPE_DECIMAL = 13,
    /** xs:integer, derived from xs:decimal */
    XP3_TYPE_INTEGER = 14,
    /** xs:nonPositiveInteger, derived from xs:integer */
    XP3_TYPE_NON_POSITIVE_INTEGER = 15,
    /** xs:negativeInteger, derived from xs:nonPositiveInteger */
    XP3_TYPE_NEGATIVE_INTEGER = 16,
    /** xs:long, derived from xs:integer */
    XP3_TYPE_LONG = 17,
    /** xs:int, derived from xs:long */
    XP3_TYPE_INT = 18,
    /** xs:short, derived from xs:int */
    XP3_TYPE_SHORT = 19,
    /** xs:byte, derived from xs:short */
    XP3_TYPE_BYTE = 20,
    /** xs:nonNegativeInteger, derived from xs:integer */
    XP3_TYPE_NON_NEGATIVE_INTEGER = 21,
    /** xs:unsignedLong, derived from xs:nonNegativeInteger */
    XP3_TYPE_UNSIGNED_LONG = 22,
    /** xs:unsignedInt, derived from xs:unsignedLong */
    XP3_TYPE_UNSIGNED_INT = 23,
    /** xs:unsignedShort, derived from xs:unsignedInt */
    XP3_TYPE_UNSIGNED_SHORT = 24,
    /** xs:unsignedByte, derived from xs:unsignedShort */
    XP3_TYPE_UNSIGNED_BYTE = 25,
    /** xs:positiveInteger, derived from xs:nonNegativeInteger */
    XP3_TYPE_POSITIVE_INTEGER = 26,
    /** xs:float, derived from xs:anyAtomicType */
    XP3_TYPE_FLOAT = 27,
    /** xs:double, derived from xs:anyAtomicType */
    XP3_TYPE_DOUBLE = 28,
    /** xs:duration, derived from xs:anyAtomicType */
    XP3_TYPE_DURATION = 29,
    /** xs:yearMonthDuration, derived from xs:duration */
    XP3_TYPE_YEAR_MONTH_DURATION = 30,
    /** xs:dayTimeDuration, derived from xs:duration */
    XP3_TYPE_DAY_TIME_DURATION = 31,
    /** xs:dateTime, derived from xs:anyAtomicType */
    XP3_TYPE_DATE_TIME = 32,
    /** xs:dateTimeStamp, derived from xs:dateTime */
    XP3_TYPE_DATE_TIME_STAMP = 33,
    /** xs:time, derived from xs:anyAtomicType */
    XP3_TYPE_TIME = 34,
    /** xs:date, derived from xs:anyAtomicType */
    XP3_TYPE_DATE = 35,
    /** xs:gYearMonth, derived from xs:anyAtomicType */
    XP3_TYPE_G_YEAR_MONTH = 36,
    /** xs:gYear, derived from xs:anyAtomicType */
    XP3_TYPE_G_YEAR = 37,
    /** xs:gMonthDay, derived from xs:anyAtomicType */
    XP3_TYPE_G_MONTH_DAY = 38,
    /** xs:gDay, derived from xs:anyAtomicType */
    XP3_TYPE_G_DAY = 39,
    /** xs:gMonth, derived from xs:anyAtomicType */
    XP3_TYPE_G_MONTH = 40,
    /** xs:hexBinary, derived from xs:anyAtomicType */
    XP3_TYPE_HEX_BINARY = 41,
    /** xs:base64Binary, derived from xs:anyAtomicType */
    XP3_TYPE_BASE64_BINARY = 42,
    /** xs:anyURI, derived from xs:anyAtomicType */
    XP3_TYPE_ANY_URI = 43,
    /** xs:QName, derived from xs:anyAtomicType */
    XP3_TYPE_QNAME = 44,
    /** xs:NOTATION, derived from xs:anyAtomicType */
    XP3_TYPE_NOTATION = 45
} xp3AtomicType;

/**
 * Specify the language level of the XPath expression. The default is
 * #XP3_XPATH_31.
 */
typedef enum {
    /** XPath 2.0 */
    XP3_XPATH_20 = 20,
    /** XPath 3.0 */
    XP3_XPATH_30 = 30,
    /** XPath 3.1 */
    XP3_XPATH_31 = 31
} xp3LanguageLevel;

/**
 * The call of an extension function, passed to its implementation.
 * Opaque, and valid only during that call.
 */
typedef struct _xp3FunctionCall xp3FunctionCall;

/**
 * The implementation of an extension function.
 *
 * It returns a new sequence, which the library owns from then on: one
 * made with the xp3New*Sequence() functions, or an argument kept with
 * xp3SequenceRef(), returning the pointer that gives, which may be a
 * copy, and NULL if it failed. The result is converted to the
 * declared result type and checked like the arguments, so a wrong
 * result raises XPTY0004 instead of reaching the evaluator.
 *
 * On error it returns NULL, after xp3FunctionError(); NULL without an
 * error is taken as a failed allocation (NO_MEMORY), since that's why
 * the xp3New*Sequence() functions return NULL.
 *
 * A compiled expression can be evaluated by several threads at once,
 * so the implementation may run concurrently. It calls a function item
 * it was given with xp3FunctionCallItem(), within the evaluation of
 * the call and its limits. It may evaluate other expressions, but not
 * with the dynamic context of the call.
 *
 * @param call      the call, for errors, the evaluation's user data and
 *                  calling function items
 * @param args      the arguments, converted to the declared parameter
 *                  types by the function conversion rules (XPath 3.1,
 *                  3.1.5.2); borrowed, valid during the call
 * @param count     the number of arguments, the arity of the signature
 * @param userData  the pointer given to xp3RegisterFunction()
 * @returns the result, or NULL on error
 */
typedef xp3Sequence *(*xp3FunctionImpl)(xp3FunctionCall *call,
                                        xp3Sequence **args, int count,
                                        void *userData);

/**
 * Properties of an extension function (F&O 3.1, 1.7.4). Without
 * flags, a function is taken to be nondeterministic and is called on
 * each evaluation, also with constant arguments.
 */
typedef enum {
    /** Same arguments give the same result, without side effects, so a
     * call with constant arguments may be evaluated once, at compile
     * time (constant folding). */
    XP3_FUNCTION_DETERMINISTIC = 1 << 0
} xp3FunctionFlags;

/**
 * Passed to xp3SetImplicitTimezone() instead of an offset, to go back
 * to the default implicit timezone.
 */
#define XP3_TIMEZONE_LOCAL INT_MIN

/**
 * Called by fn:trace (F&O 3.1, 3.2.1) with the value and the label.
 *
 * @param value     the first argument; borrowed, valid during the call,
 *                  read with the xp3Sequence*() accessors
 * @param label     the second argument in UTF-8, or NULL for fn:trace#1
 * @param userData  the pointer given to xp3SetTraceFunc()
 */
typedef void (*xp3TraceFunc)(const xp3Sequence *value,
                             const xmlChar *label, void *userData);

/**
 * Returns the document for a URI, for fn:doc and fn:doc-available
 * (F&O 3.1, 14.6). The library has no file or network access of its
 * own: this function is the only way an expression reaches a document
 * it wasn't given.
 *
 * The URI is absolute: the library resolves the argument of fn:doc
 * against the static base URI first. In one evaluation the resolver is
 * called once per URI, and the same URI gives the same document, as
 * the specification requires.
 *
 * The application owns the document. It must stay alive, unchanged,
 * until every result sequence that may hold its nodes is freed. The
 * library never frees it.
 *
 * A compiled expression can be evaluated by several threads at once,
 * so the resolver may run concurrently; it may evaluate other
 * expressions, but not with the dynamic context of the evaluation
 * that called it.
 *
 * @param uri       the absolute URI in UTF-8; borrowed
 * @param userData  the pointer given to xp3SetDocumentResolver()
 * @returns the document, or NULL if there is none or access is
 *          refused: fn:doc then raises FODC0002 and fn:doc-available
 *          returns false
 */
typedef xmlDocPtr (*xp3DocumentResolver)(const xmlChar *uri,
                                         void *userData);

/**
 * Returns the bytes of a text resource, for fn:unparsed-text,
 * fn:unparsed-text-lines and fn:unparsed-text-available (F&O 3.1,
 * 14.6.5 to 14.6.7), and for fn:json-doc (17.5.2), which reads its
 * resource as fn:unparsed-text does. The library has no file or network
 * access of its own: this function is the only way an expression reads
 * a text resource. It is separate from the document resolver, as F&O
 * 3.1 keeps text resources apart from documents.
 *
 * The URI is absolute and has no fragment identifier: the library
 * resolves the argument against the static base URI first, and raises
 * FOUT1170 for a fragment identifier without calling the resolver. In
 * one evaluation the resolver is called once per URI, whichever of
 * these functions asks, and the same URI and encoding give the same
 * text.
 *
 * The library decodes the bytes itself, the same way on every
 * platform. Without an encoding argument, and always for fn:json-doc,
 * it reads UTF-8, UTF-16 or UTF-32, told apart by a byte order mark or
 * by the first bytes. The encoding argument of the unparsed-text
 * functions may name UTF-8, UTF-16, UTF-16LE, UTF-16BE, UTF-32,
 * UTF-32LE, UTF-32BE, ISO-8859-1 (also latin1 and l1) and US-ASCII
 * (also ascii), in any case; it wins over a byte order mark. Bytes that
 * don't decode raise FOUT1190, with or without an encoding argument,
 * and the unparsed-text functions also raise FOUT1190 for characters
 * XML 1.0 doesn't allow.
 *
 * A compiled expression can be evaluated by several threads at once,
 * so the resolver may run concurrently; it may evaluate other
 * expressions, but not with the dynamic context of the evaluation
 * that called it.
 *
 * @param uri       the absolute URI in UTF-8; borrowed
 * @param userData  the pointer given to xp3SetTextResolver()
 * @param data      set to a buffer allocated with xmlMalloc() that
 *                  holds the bytes; the library takes it over and
 *                  frees it with xmlFree(). It may stay NULL for a
 *                  resource of zero bytes.
 * @param size      set to the number of bytes
 * @returns 0, or -1 if there is no such resource or access is refused:
 *          the functions then raise FOUT1170, and
 *          fn:unparsed-text-available returns false. After -1, *data
 *          is ignored.
 */
typedef int (*xp3TextResolver)(const xmlChar *uri, void *userData,
                               unsigned char **data, size_t *size);

/**
 * The properties of a decimal format (XPath 3.1, 2.1.1, "statically
 * known decimal formats"; F&O 3.1, 4.7.1).
 */
typedef enum {
    /** separates the integer and the fraction part; default "." */
    XP3_DECIMAL_FORMAT_DECIMAL_SEPARATOR = 0,
    /** separates groups of digits; default "," */
    XP3_DECIMAL_FORMAT_GROUPING_SEPARATOR,
    /** the string for infinity; default "Infinity" */
    XP3_DECIMAL_FORMAT_INFINITY,
    /** the sign of a negative number; default "-" */
    XP3_DECIMAL_FORMAT_MINUS_SIGN,
    /** the string for NaN; default "NaN" */
    XP3_DECIMAL_FORMAT_NAN,
    /** the percent sign; default "%" */
    XP3_DECIMAL_FORMAT_PERCENT,
    /** the per-mille sign; default U+2030 */
    XP3_DECIMAL_FORMAT_PER_MILLE,
    /** the digit zero, which selects the family of ten digits;
     *  default "0" */
    XP3_DECIMAL_FORMAT_ZERO_DIGIT,
    /** an optional digit in the picture; default "#" */
    XP3_DECIMAL_FORMAT_DIGIT,
    /** separates the positive and the negative sub-picture;
     *  default ";" */
    XP3_DECIMAL_FORMAT_PATTERN_SEPARATOR,
    /** separates the mantissa and the exponent in the picture and in
     *  the result; default "e". Used at XPath 3.1 only. */
    XP3_DECIMAL_FORMAT_EXPONENT_SEPARATOR
} xp3DecimalFormatProperty;

/**
 * One property of a decimal format and its value.
 */
typedef struct {
    /** which property */
    xp3DecimalFormatProperty property;
    /** the value in UTF-8: one character, except for
     *  XP3_DECIMAL_FORMAT_INFINITY and XP3_DECIMAL_FORMAT_NAN, which
     *  take any string */
    const xmlChar *value;
} xp3DecimalFormatSetting;

/*
 * Version
 */
XP3PUBFUN const char *
		    xp3GetVersion		(void);
XP3PUBFUN int
		    xp3GetVersionNumber		(void);

/*
 * Errors
 */
XP3PUBFUN const xmlChar *
		    xp3ErrorCode		(const xp3Error *error);
XP3PUBFUN const xmlChar *
		    xp3ErrorNamespace		(const xp3Error *error);
XP3PUBFUN const xmlChar *
		    xp3ErrorMessage		(const xp3Error *error);
XP3PUBFUN int
		    xp3ErrorLine		(const xp3Error *error);
XP3PUBFUN int
		    xp3ErrorColumn		(const xp3Error *error);
XP3PUBFUN void
		    xp3ErrorFree		(xp3Error *error);

/*
 * Static context
 */
XP3PUBFUN xp3StaticContext *
		    xp3NewStaticContext		(void);
XP3PUBFUN void
		    xp3FreeStaticContext	(xp3StaticContext *ctx);
XP3PUBFUN int
		    xp3SetStaticContextLanguageLevel(xp3StaticContext *ctx,
						 xp3LanguageLevel level);
XP3PUBFUN int
		    xp3DeclareNamespace		(xp3StaticContext *ctx,
						 const xmlChar *prefix,
						 const xmlChar *uri);
XP3PUBFUN int
		    xp3SetDefaultElementNamespace(xp3StaticContext *ctx,
						 const xmlChar *uri);
XP3PUBFUN int
		    xp3DeclareVariable		(xp3StaticContext *ctx,
						 const xmlChar *uri,
						 const xmlChar *localName);
XP3PUBFUN int
		    xp3SetBaseURI		(xp3StaticContext *ctx,
						 const xmlChar *uri);
XP3PUBFUN int
		    xp3DeclareDecimalFormat	(xp3StaticContext *ctx,
						 const xmlChar *uri,
						 const xmlChar *name,
						 const xp3DecimalFormatSetting *settings,
						 size_t count);

/*
 * Extension functions
 */
XP3PUBFUN int
		    xp3RegisterFunction		(xp3StaticContext *ctx,
						 const xmlChar *signature,
						 int flags,
						 xp3FunctionImpl impl,
						 void *userData,
						 xp3Error **error);
XP3PUBFUN void
		    xp3FunctionError		(xp3FunctionCall *call,
						 const xmlChar *uri,
						 const xmlChar *localName,
						 const xmlChar *message);
XP3PUBFUN void *
		    xp3FunctionUserData		(xp3FunctionCall *call);
XP3PUBFUN xp3Sequence *
		    xp3FunctionCallItem		(xp3FunctionCall *call,
						 const xp3Sequence *seq,
						 size_t index,
						 xp3Sequence **args,
						 size_t count);

/*
 * Compiling
 */
XP3PUBFUN xp3Expr *
		    xp3Compile			(const xp3StaticContext *ctx,
						 const xmlChar *expr,
						 xp3Error **error);
XP3PUBFUN void
		    xp3FreeExpr			(xp3Expr *expr);

/*
 * Dynamic context
 */
XP3PUBFUN xp3DynamicContext *
		    xp3NewDynamicContext	(void);
XP3PUBFUN void
		    xp3FreeDynamicContext	(xp3DynamicContext *ctx);
XP3PUBFUN int
		    xp3SetContextNode		(xp3DynamicContext *ctx,
						 xmlNodePtr node);
XP3PUBFUN int
		    xp3BindVariable		(xp3DynamicContext *ctx,
						 const xmlChar *uri,
						 const xmlChar *localName,
						 xp3Sequence *value);
XP3PUBFUN int
		    xp3SetMaxSequenceLength	(xp3DynamicContext *ctx,
						 size_t max);
XP3PUBFUN int
		    xp3SetMaxSteps		(xp3DynamicContext *ctx,
						 uint64_t max);
XP3PUBFUN int
		    xp3SetMaxDepth		(xp3DynamicContext *ctx,
						 unsigned int max);
XP3PUBFUN int
		    xp3SetDynamicContextUserData(xp3DynamicContext *ctx,
						 void *userData);
XP3PUBFUN int
		    xp3SetCurrentDateTime	(xp3DynamicContext *ctx,
						 const xmlChar *dateTime);
XP3PUBFUN int
		    xp3SetImplicitTimezone	(xp3DynamicContext *ctx,
						 int minutes);
XP3PUBFUN int
		    xp3SetTraceFunc		(xp3DynamicContext *ctx,
						 xp3TraceFunc func,
						 void *userData);
XP3PUBFUN int
		    xp3SetDocumentResolver	(xp3DynamicContext *ctx,
						 xp3DocumentResolver resolver,
						 void *userData);
XP3PUBFUN int
		    xp3SetTextResolver		(xp3DynamicContext *ctx,
						 xp3TextResolver resolver,
						 void *userData);
XP3PUBFUN int
		    xp3SetEnvironment		(xp3DynamicContext *ctx,
						 const char *const *env);

/*
 * Evaluating
 */
XP3PUBFUN xp3Sequence *
		    xp3Evaluate			(const xp3Expr *expr,
						 xp3DynamicContext *ctx,
						 xp3Error **error);
XP3PUBFUN int
		    xp3EvaluateBoolean		(const xp3Expr *expr,
						 xp3DynamicContext *ctx,
						 xp3Error **error);

/*
 * Atomic types
 */
XP3PUBFUN const xmlChar *
		    xp3AtomicTypeName		(xp3AtomicType type);
XP3PUBFUN int
		    xp3AtomicTypeDerivesFrom	(xp3AtomicType type,
						 xp3AtomicType ancestor);

/*
 * Sequences. A node that xp3SequenceNode() returns from a tree the
 * library built stays valid while the sequence lives (xp3Sequence).
 */
XP3PUBFUN xp3Sequence *
		    xp3NewNodeSequence		(xmlNodePtr *nodes,
						 size_t count);
XP3PUBFUN xp3Sequence *
		    xp3NewStringSequence	(const xmlChar **strs,
						 size_t count);
XP3PUBFUN xp3Sequence *
		    xp3NewIntegerSequence	(const int64_t *values,
						 size_t count);
XP3PUBFUN xp3Sequence *
		    xp3NewDoubleSequence	(const double *values,
						 size_t count);
XP3PUBFUN xp3Sequence *
		    xp3NewBooleanSequence	(const int *values,
						 size_t count);
XP3PUBFUN xp3Sequence *
		    xp3NewAtomicSequence	(xp3AtomicType type,
						 const xmlChar **lexicals,
						 size_t count,
						 xp3Error **error);
XP3PUBFUN void
		    xp3FreeSequence		(xp3Sequence *seq);
XP3PUBFUN xp3Sequence *
		    xp3SequenceRef		(xp3Sequence *seq);
XP3PUBFUN size_t
		    xp3SequenceLength		(const xp3Sequence *seq);
XP3PUBFUN int
		    xp3SequenceItemKind		(const xp3Sequence *seq,
						 size_t index);
XP3PUBFUN xmlNodePtr
		    xp3SequenceNode		(const xp3Sequence *seq,
						 size_t index);
XP3PUBFUN xmlChar *
		    xp3SequenceStringValue	(const xp3Sequence *seq,
						 size_t index);
XP3PUBFUN int
		    xp3SequenceAtomicType	(const xp3Sequence *seq,
						 size_t index);
XP3PUBFUN int
		    xp3SequenceInteger		(const xp3Sequence *seq,
						 size_t index,
						 int64_t *value);
XP3PUBFUN int
		    xp3SequenceDouble		(const xp3Sequence *seq,
						 size_t index,
						 double *value);
XP3PUBFUN int
		    xp3SequenceBoolean		(const xp3Sequence *seq,
						 size_t index);
XP3PUBFUN int
		    xp3SequenceFunctionArity	(const xp3Sequence *seq,
						 size_t index);
XP3PUBFUN int
		    xp3SequenceFunctionName	(const xp3Sequence *seq,
						 size_t index,
						 const xmlChar **uri,
						 const xmlChar **localName);

/*
 * Maps
 */
XP3PUBFUN int
		    xp3SequenceMapSize		(const xp3Sequence *seq,
						 size_t index,
						 size_t *size);
XP3PUBFUN xp3Sequence *
		    xp3SequenceMapKeys		(const xp3Sequence *seq,
						 size_t index);
XP3PUBFUN xp3Sequence *
		    xp3SequenceMapGet		(const xp3Sequence *seq,
						 size_t index,
						 const xp3Sequence *key);
XP3PUBFUN xp3Sequence *
		    xp3NewMapSequence		(xp3Sequence **keys,
						 xp3Sequence **values,
						 size_t count,
						 xp3Error **error);

/*
 * Arrays
 */
XP3PUBFUN int
		    xp3SequenceArraySize	(const xp3Sequence *seq,
						 size_t index,
						 size_t *size);
XP3PUBFUN xp3Sequence *
		    xp3SequenceArrayMember	(const xp3Sequence *seq,
						 size_t index,
						 size_t position);
XP3PUBFUN xp3Sequence *
		    xp3NewArraySequence		(xp3Sequence **members,
						 size_t count,
						 xp3Error **error);

/*
 * Calling function items
 */
XP3PUBFUN xp3Sequence *
		    xp3CallFunction		(const xp3Sequence *seq,
						 size_t index,
						 xp3DynamicContext *ctx,
						 xp3Sequence **args,
						 size_t count,
						 xp3Error **error);

#ifdef __cplusplus
}
#endif

#endif /* XP3_XPATH3_H */
