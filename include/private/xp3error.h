/**
 * @file
 *
 * @brief Error objects (internal)
 *
 * @copyright Copyright (C) 2026 Antonio Nešić (nesic.antonio@gmail.com).
 * See COPYING for the status of this software.
 *
 * @author Antonio Nešić (nesic.antonio@gmail.com)
 */

#ifndef XP3_XP3ERROR_H
#define XP3_XP3ERROR_H

#include <stdarg.h>

#include <libxml/xmlerror.h>
#include <libxml/xmlstring.h>

#include <libxpath3/xpath3.h>

/** Namespace of the W3C error codes */
#define XP3_ERR_NS "http://www.w3.org/2005/xqt-errors"

/**
 * Built-in error codes. Raising an error uses the enum, and the API
 * exposes the QName (for example "XPTY0004") and the namespace
 * (XP3_ERR_NS) for the error.
 */

typedef enum
{
    XP3_ERR_OK = 0,
    XP3_ERR_NO_MEMORY, /* not a W3C code: allocation failed */
    XP3_ERR_LIMIT,     /* XPDY0130: an implementation limit hit */
    XP3_ERR_UNSUPPORTED, /* not a W3C code: not implemented yet */
    XP3_ERR_NEEDS_CONTEXT, /* not a W3C code: constant folding needs
                            * the implicit timezone or the clock, which
                            * only an evaluation has */
    XP3_ERR_XPST0003,  /* syntax error */
    XP3_ERR_XPST0008,  /* undeclared variable */
    XP3_ERR_XPST0010,  /* namespace axis not supported */
    XP3_ERR_XPST0017,  /* unknown function or wrong arity */
    XP3_ERR_XPST0051,  /* sequence type with a non-atomic type */
    XP3_ERR_XPST0080,  /* cast to an abstract type */
    XP3_ERR_XPST0081,  /* unbound namespace prefix */
    XP3_ERR_XQST0034,  /* function name and arity registered twice */
    XP3_ERR_XQST0039,  /* duplicate parameter name */
    XP3_ERR_XQST0045,  /* function name in a reserved namespace */
    XP3_ERR_XQST0052,  /* cast to an unknown or complex type */
    XP3_ERR_XQST0060,  /* function name in no namespace */
    XP3_ERR_XQST0070,  /* the xmlns namespace in a name */
    XP3_ERR_XPDY0002,  /* context item or variable value absent */
    XP3_ERR_XPDY0050,  /* the root of the context node is no document */
    XP3_ERR_XQDY0137,  /* two entries of a map constructor with the same
                        * key */
    XP3_ERR_XPTY0004,  /* type error */
    XP3_ERR_XPTY0018,  /* last step mixes nodes and other items */
    XP3_ERR_XPTY0019,  /* non-node on the left of a path step */
    XP3_ERR_XPTY0020,  /* the context item of an axis step is no node */
    XP3_ERR_XPTY0117,  /* untyped value for a namespace-sensitive type */
    XP3_ERR_FOAP0001,  /* fn:apply with the wrong number of arguments */
    XP3_ERR_FOAR0001,  /* division by zero */
    XP3_ERR_FOAR0002,  /* number too large, such as an arity */
    XP3_ERR_FOAY0001,  /* a position outside an array */
    XP3_ERR_FOAY0002,  /* a negative length of a subarray */
    XP3_ERR_FORG0001,  /* invalid value for cast */
    XP3_ERR_FORG0002,  /* invalid argument to fn:resolve-uri */
    XP3_ERR_FORG0003,  /* fn:zero-or-one with more than one item */
    XP3_ERR_FORG0004,  /* fn:one-or-more with the empty sequence */
    XP3_ERR_FORG0005,  /* fn:exactly-one without exactly one item */
    XP3_ERR_FORG0006,  /* no effective boolean value */
    XP3_ERR_FORG0008,  /* fn:dateTime with two different timezones */
    XP3_ERR_FORG0009,  /* fn:resolve-uri failed to resolve */
    XP3_ERR_FORG0010,  /* fn:parse-ietf-date got an invalid date */
    XP3_ERR_FORX0001,  /* invalid regular expression flags */
    XP3_ERR_FORX0002,  /* invalid regular expression */
    XP3_ERR_FORX0003,  /* regular expression matches the empty string */
    XP3_ERR_FORX0004,  /* invalid replacement string */
    XP3_ERR_FOCA0001,  /* value too large for xs:decimal */
    XP3_ERR_FOCA0002,  /* invalid value: NaN or INF to a decimal type */
    XP3_ERR_FOCA0003,  /* value too large for xs:integer */
    XP3_ERR_FOCA0005,  /* NaN as a factor or divisor of a duration */
    XP3_ERR_FOCH0001,  /* code point not allowed in XML */
    XP3_ERR_FOCH0002,  /* unsupported collation */
    XP3_ERR_FOCH0003,  /* unsupported normalization form */
    XP3_ERR_FODC0001,  /* fn:id or fn:idref outside a document */
    XP3_ERR_FODC0002,  /* no document or collection for a URI */
    XP3_ERR_FODC0005,  /* the argument of fn:doc is not a URI */
    XP3_ERR_FODC0006,  /* the string of fn:parse-xml or
                        * fn:parse-xml-fragment is not well-formed */
    XP3_ERR_FODF1280,  /* invalid or undeclared decimal format name */
    XP3_ERR_FODF1310,  /* invalid picture of fn:format-integer or
                        * fn:format-number */
    XP3_ERR_FODT0001,  /* overflow in date or time arithmetic */
    XP3_ERR_FODT0002,  /* overflow in duration arithmetic */
    XP3_ERR_FODT0003,  /* invalid timezone value */
    XP3_ERR_FOFD1340,  /* invalid picture, calendar or language of a
                        * date formatting function */
    XP3_ERR_FOFD1350,  /* a date formatting picture asks for a component
                        * the value doesn't have */
    XP3_ERR_FOJS0001,  /* JSON syntax error */
    XP3_ERR_FOJS0003,  /* duplicate keys where the option rejects
                        * them */
    XP3_ERR_FOJS0004,  /* fn:json-to-xml can't validate */
    XP3_ERR_FOJS0005,  /* invalid value of an option */
    XP3_ERR_FOJS0006,  /* invalid XML representation of JSON */
    XP3_ERR_FOJS0007,  /* invalid escape in fn:xml-to-json input */
    XP3_ERR_FONS0004,  /* no namespace bound to a prefix */
    XP3_ERR_FONS0005,  /* no static base URI to resolve against */
    XP3_ERR_FOTY0013,  /* atomizing a function item */
    XP3_ERR_FOTY0014,  /* the string value of a function item */
    XP3_ERR_FOTY0015,  /* fn:deep-equal of a function item */
    XP3_ERR_FOUT1170,  /* no text resource for a URI */
    XP3_ERR_FOUT1190,  /* a text resource can't be decoded */
    XP3_ERR_USER       /* raised by fn:error, QName stored in the object */
} xp3ErrCode;

struct _xp3Error
{
    xp3ErrCode code;
    xmlChar *codeNs;    /* only for XP3_ERR_USER, otherwise NULL */
    xmlChar *codeLocal; /* only for XP3_ERR_USER, otherwise NULL */
    xmlChar *message;   /* may be NULL */
    int line;
    int column;
    int isStatic; /* if true, the error object is static and should not
                   * be freed */
};

/*
 * On MinGW, GCC checks the printf archetype against the Microsoft
 * runtime, which lacks %zu. The build defines __USE_MINGW_ANSI_STDIO,
 * so the formatting functions are C99 ones, which gnu_printf checks.
 */
xp3Error *xp3ErrorNew(xp3ErrCode code, int line, int column,
                      const char *format, ...)
#if defined(__MINGW32__)
__attribute__((format(gnu_printf, 4, 5)))
#elif defined(__GNUC__)
__attribute__((format(printf, 4, 5)))
#endif
;

xp3Error *xp3ErrorNewV(xp3ErrCode code, int line, int column,
                       const char *format, va_list args);
xp3Error *xp3ErrorNewUser(const xmlChar *codeNs, const xmlChar *codeLocal,
                          const xmlChar *message);
xp3Error *xp3ErrorNoMemory(void);
void xp3ErrorReport(const xp3Error *error, xmlStructuredErrorFunc handler,
                    void *userData);
const char *xp3ErrCodeName(xp3ErrCode code);

#endif /* XP3_XP3ERROR_H */