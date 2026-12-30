/*
 * xp3fnparse.c: fn:parse-xml and fn:parse-xml-fragment
 *
 * Implementations of the functions of F&O 3.1, 14.7.1 and 14.7.2,
 * https://www.w3.org/TR/2017/REC-xpath-functions-31-20170321/, bound
 * to their signatures in xp3func.c. Each call parses its string with
 * libxml2 into a document of its own, held as every tree the library
 * builds (xp3tree.c, doc/DESIGN.md 4.6).
 *
 * The parse never reads anything outside the string (D102). The
 * string is parsed as UTF-8, whatever its XML declaration says, with
 * entities substituted, as XDM 3.1, 3.2 requires, and the internal
 * subset honoured: its entities, attribute defaults and IDs. Nothing
 * is validated. The refusal works through the parser context, never
 * through libxml2's global entity loader, so that it holds on every
 * libxml2 version from 2.9, where XML_PARSE_NO_XXE doesn't exist:
 *
 * - the handler of the external subset does nothing, so the external
 *   DTD is not read;
 * - external entities, general and parameter, are never declared to
 *   libxml2, only remembered by name, so libxml2 finds none to load;
 * - the handlers that find entities look them up themselves, and
 *   refuse a reference to an external entity or to a general entity
 *   that isn't declared; the parse then fails with FODC0006, and the
 *   parser is never stopped from these handlers;
 * - a fatal error before the document exists stops the parser, so
 *   that libxml2 never declares entities past the handler above, as
 *   it does after such an error;
 * - the handler that resolves external resources refuses all.
 *
 * Errors go to a structured handler of the parser context, never to a
 * global one, so libxml2's messages end up in the description of
 * FODC0006 and never on stderr.
 *
 * fn:parse-xml-fragment checks the text declaration itself, then
 * parses the rest inside a wrapper element and moves the wrapper's
 * children under the document node.
 *
 * Copyright (C) 2026 Antonio Nešić <nesic.antonio@gmail.com>
 * See COPYING for the status of this software.
 *
 * Author: Antonio Nešić <nesic.antonio@gmail.com>
 */

#include <limits.h>
#include <stdint.h>
#include <string.h>

#include <libxml/SAX2.h>
#include <libxml/entities.h>
#include <libxml/hash.h>
#include <libxml/parser.h>
#include <libxml/tree.h>
#include <libxml/xmlerror.h>
#include <libxml/xmlmemory.h>
#include <libxml/xmlstring.h>
#include <libxml/xmlversion.h>

#include "private/xp3error.h"
#include "private/xp3func.h"
#include "private/xp3tree.h"
#include "private/xp3value.h"

/*
 * The options of every parse: entities substituted, attribute defaults
 * of the DTD added, no network, the encoding declaration ignored,
 * CDATA sections as text. Never XML_PARSE_HUGE, so libxml2's limits on
 * depth and entity expansion hold. XML_PARSE_NO_XXE, from libxml2
 * 2.13, is one more lock on what the handlers below already refuse.
 */
#if LIBXML_VERSION >= 21300
  #define XP3_PARSE_OPTIONS (XML_PARSE_NOENT | XML_PARSE_DTDATTR | \
                             XML_PARSE_NONET | XML_PARSE_IGNORE_ENC | \
                             XML_PARSE_NOCDATA | XML_PARSE_NO_XXE)
#else
  #define XP3_PARSE_OPTIONS (XML_PARSE_NOENT | XML_PARSE_DTDATTR | \
                             XML_PARSE_NONET | XML_PARSE_IGNORE_ENC | \
                             XML_PARSE_NOCDATA)
#endif

/* The error of a structured error handler, const from libxml2 2.12 */
#if LIBXML_VERSION >= 21200
typedef const xmlError *xp3XmlErrorPtr;
#else
typedef xmlError *xp3XmlErrorPtr;
#endif

/* The wrapper of fn:parse-xml-fragment */
#define XP3_WRAPPER_START "<w>"
#define XP3_WRAPPER_END "</w>"

/* The keys of the external entities remembered */
#define XP3_GENERAL_ENTITY BAD_CAST "general"
#define XP3_PARAMETER_ENTITY BAD_CAST "parameter"

/* The state of a parse, the _private of its parser context, and of the
 * contexts libxml2 2.9 makes for the content of entities */
typedef struct {
    xmlHashTablePtr external;   /* the names of the external entities
                                 * declared, by kind */
    xmlChar *message;           /* the first error libxml2 reported */
    int line;                   /* its line */
    xmlChar *refusedName;       /* the first entity refused, or NULL;
                                 * the parse then fails */
    int noMemory;
} xp3XmlParse;

/*
 * The handlers
 */

static xp3XmlParse *
parseState(void *ctx) {
    xmlParserCtxtPtr ctxt = ctx;

    return((xp3XmlParse *) ctxt->_private);
}

/*
 * Refuse a reference to an entity the parse doesn't read: an external
 * one, or one not declared. The name is kept for the error, and the
 * parse fails when it ends. The parser is not stopped: before 2.9.11,
 * libxml2 loops forever in an attribute value whose entity lookup
 * stopped it, as the lookup then returns without moving on.
 */
static void
refuseEntity(void *ctx, const xmlChar *name) {
    xp3XmlParse *state = parseState(ctx);

    if (name == NULL)
        name = BAD_CAST "";
    if (state->refusedName == NULL) {
        state->refusedName = xmlStrdup(name);
        if (state->refusedName == NULL)
            state->noMemory = 1;
    }
}

/*
 * Keep the first error libxml2 reports, and whether memory ran out.
 *
 * A fatal error before the document exists, in the XML declaration or
 * the handling of the encoding, stops the parser. Otherwise libxml2
 * 2.9 goes on into the DTD without the document and declares external
 * entities itself, past declareEntity(), in a document of its own,
 * where its fallbacks to xmlSAX2GetEntity() find and load them. Such
 * a string is never well-formed. No entity is decoded yet before the
 * document exists, so this stop can't make libxml2 loop as a stop in
 * an entity lookup does (refuseEntity()).
 */
static void
recordError(void *ctx, xp3XmlErrorPtr error) {
    xmlParserCtxtPtr ctxt = ctx;
    xp3XmlParse *state = parseState(ctx);
    size_t len;

    if ((error->level == XML_ERR_FATAL) && (ctxt->myDoc == NULL))
        xmlStopParser(ctxt);
    if (error->code == XML_ERR_NO_MEMORY) {
        state->noMemory = 1;
        return;
    }
    if ((error->level < XML_ERR_ERROR) || (state->message != NULL) ||
        (error->message == NULL))
        return;
    state->message = xmlStrdup(BAD_CAST error->message);
    if (state->message == NULL) {
        state->noMemory = 1;
        return;
    }
    /* libxml2 ends its messages with a newline */
    len = strlen((const char *) state->message);
    while ((len > 0) && (state->message[len - 1] == '\n'))
        state->message[--len] = 0;
    state->line = error->line;
}

/* The external subset is never read */
static void
skipExternalSubset(void *ctx, const xmlChar *name,
                   const xmlChar *externalId, const xmlChar *systemId) {
    (void) ctx;
    (void) name;
    (void) externalId;
    (void) systemId;
}

/* No external resource is ever loaded */
static xmlParserInputPtr
refuseResource(void *ctx, const xmlChar *publicId,
               const xmlChar *systemId) {
    (void) publicId;
    refuseEntity(ctx, systemId);
    return(NULL);
}

static int
isExternalEntity(int type) {
    return((type == XML_EXTERNAL_GENERAL_PARSED_ENTITY) ||
           (type == XML_EXTERNAL_GENERAL_UNPARSED_ENTITY) ||
           (type == XML_EXTERNAL_PARAMETER_ENTITY));
}

/*
 * Declare an internal entity to libxml2, and only remember the name of
 * an external one, so that libxml2 has nothing to load. The first
 * declaration of a name binds (XML 1.0, 4.2), so a later one of the
 * same name is dropped, whether the first was internal or external.
 */
static void
declareEntity(void *ctx, const xmlChar *name, int type,
              const xmlChar *publicId, const xmlChar *systemId,
              xmlChar *content) {
    xmlParserCtxtPtr ctxt = ctx;
    xp3XmlParse *state = parseState(ctx);
    int isParameter = (type == XML_INTERNAL_PARAMETER_ENTITY) ||
                      (type == XML_EXTERNAL_PARAMETER_ENTITY);
    const xmlChar *kind = XP3_GENERAL_ENTITY;
    xmlEntityPtr declared;

    if (isParameter)
        kind = XP3_PARAMETER_ENTITY;
    if (xmlHashLookup2(state->external, name, kind) != NULL)
        return;
    if (!isExternalEntity(type)) {
        xmlSAX2EntityDecl(ctx, name, type, publicId, systemId, content);
        return;
    }
    if (isParameter)
        declared = xmlGetParameterEntity(ctxt->myDoc, name);
    else
        declared = xmlGetDocEntity(ctxt->myDoc, name);
    if (declared != NULL)
        return;
    /* The parse goes on and fails when it ends */
    if (xmlHashAddEntry2(state->external, name, kind, state) < 0)
        state->noMemory = 1;
}

/*
 * A general entity, looked up here rather than with xmlSAX2GetEntity(),
 * which before libxml2 2.9.11 loads an external entity itself. A
 * reference to one that isn't declared, external ones included, is
 * refused wherever it is, in the DTD too, as in an attribute default,
 * where libxml2 may only warn. So is the second declaration of a name
 * whose first is external: libxml2 looks the name up to keep the raw
 * value, and the first declaration binds (XML 1.0, 4.2).
 */
static xmlEntityPtr
findEntity(void *ctx, const xmlChar *name) {
    xmlParserCtxtPtr ctxt = ctx;
    xmlEntityPtr entity = NULL;

    /* Outside the DTD the predefined entities come first; in it,
     * xmlGetDocEntity() falls back to them */
    if (ctxt->inSubset == 0)
        entity = xmlGetPredefinedEntity(name);
    if ((entity == NULL) && (ctxt->myDoc != NULL))
        entity = xmlGetDocEntity(ctxt->myDoc, name);
    if (entity == NULL) {
        refuseEntity(ctx, name);
        return(NULL);
    }
    if (isExternalEntity(entity->etype)) {
        /*
         * Only libxml2's own document, made past declareEntity(), can
         * hold an external entity. Before 2.9.11, libxml2 falls back to
         * xmlSAX2GetEntity() when this returns NULL, which loads a
         * parsed one: made unparsed, it is never loaded.
         */
        if (entity->etype == XML_EXTERNAL_GENERAL_PARSED_ENTITY)
            entity->etype = XML_EXTERNAL_GENERAL_UNPARSED_ENTITY;
        refuseEntity(ctx, name);
        return(NULL);
    }
    return(entity);
}

/*
 * A parameter entity, looked up here too: a reference to an external
 * one is refused, as is the second declaration of a name whose first
 * is external; libxml2 handles one that isn't declared at all. No
 * fallback of libxml2 loads a parameter entity it finds.
 */
static xmlEntityPtr
findParameterEntity(void *ctx, const xmlChar *name) {
    xmlParserCtxtPtr ctxt = ctx;
    xp3XmlParse *state = parseState(ctx);
    xmlEntityPtr entity = NULL;

    if (ctxt->myDoc != NULL)
        entity = xmlGetParameterEntity(ctxt->myDoc, name);
    if ((entity != NULL) && isExternalEntity(entity->etype)) {
        refuseEntity(ctx, name);
        return(NULL);
    }
    if ((entity == NULL) &&
        (xmlHashLookup2(state->external, name, XP3_PARAMETER_ENTITY) !=
         NULL))
        refuseEntity(ctx, name);
    return(entity);
}

/*
 * Parsing
 */

/* Free the copies a parse state holds */
static void
stateClear(xp3XmlParse *state) {
    xmlHashFree(state->external, NULL);
    xmlFree(state->message);
    xmlFree(state->refusedName);
}

/* Record the error of a parse that failed: NO_MEMORY, or FODC0006
 * with what stopped it */
static void
parseFailed(xp3FuncCall *call, const xp3XmlParse *state,
            const char *name) {
    if (state->noMemory) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
    } else if (state->refusedName != NULL) {
        xp3FuncError(call, XP3_ERR_FODC0006, "%s reads no external "
                     "entity, and every other entity must be declared: "
                     "\"%.40s\"", name, (const char *) state->refusedName);
    } else if (state->message != NULL) {
        xp3FuncError(call, XP3_ERR_FODC0006, "%s: the string is not "
                     "well-formed XML: %s at line %d", name,
                     (const char *) state->message, state->line);
    } else {
        xp3FuncError(call, XP3_ERR_FODC0006, "%s: the string is not "
                     "well-formed XML", name);
    }
}

/*
 * Parse bytes into a document with the options and handlers above.
 * Returns the document, or NULL after recording FODC0006 or NO_MEMORY.
 */
static xmlDocPtr
parseBytes(xp3FuncCall *call, const xmlChar *bytes, size_t len,
           const char *name) {
    xmlParserCtxtPtr ctxt;
    xp3XmlParse state;
    xmlDocPtr doc = NULL;
    int ok;

    if (len > INT_MAX) {
        xp3FuncError(call, XP3_ERR_LIMIT, "the string of %s is longer "
                     "than libxml2 parses", name);
        return(NULL);
    }
    memset(&state, 0, sizeof(state));
    state.external = xmlHashCreate(0);
    ctxt = xmlNewParserCtxt();
    if ((state.external == NULL) || (ctxt == NULL)) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        goto done;
    }
    /* The handlers before the input is made, so that every error of
     * the parse is recorded; reading keeps them */
    ctxt->_private = &state;
    ctxt->sax->serror = recordError;
    ctxt->sax->externalSubset = skipExternalSubset;
    ctxt->sax->resolveEntity = refuseResource;
    ctxt->sax->entityDecl = declareEntity;
    ctxt->sax->getEntity = findEntity;
    ctxt->sax->getParameterEntity = findParameterEntity;

    /* The string is characters already: UTF-8, whatever it declares */
    doc = xmlCtxtReadMemory(ctxt, (const char *) bytes, (int) len, NULL,
                            "UTF-8", XP3_PARSE_OPTIONS);
    if (ctxt->errNo == XML_ERR_NO_MEMORY)
        state.noMemory = 1;
    /* Nothing parsed and nothing wrong: the input wasn't made, which
     * older versions of libxml2, 2.9 among them, don't record in the
     * context */
    if ((doc == NULL) && ctxt->wellFormed && (state.refusedName == NULL))
        state.noMemory = 1;
    /* A document comes back only if it is well-formed */
    ok = (doc != NULL) && ctxt->nsWellFormed && !state.noMemory &&
         (state.refusedName == NULL);
    if (!ok) {
        xmlFreeDoc(doc);
        doc = NULL;
        parseFailed(call, &state, name);
    }

done:
    xmlFreeParserCtxt(ctxt);
    stateClear(&state);
    return(doc);
}

/* The number of nodes of a document, its attributes included, without
 * descending into the DTD */
static uint64_t
countNodes(xmlDocPtr doc) {
    xmlNodePtr node = doc->children;
    uint64_t count = 1;

    while (node != NULL) {
        xmlAttrPtr attr;

        count++;
        if (node->type == XML_ELEMENT_NODE) {
            for (attr = node->properties; attr != NULL; attr = attr->next)
                count++;
            if (node->children != NULL) {
                node = node->children;
                continue;
            }
        }
        while (node->next == NULL) {
            node = node->parent;
            if ((node == NULL) || (node == (xmlNodePtr) doc))
                return(count);
        }
        node = node->next;
    }
    return(count);
}

/*
 * The result of a parse: the document held as a tree of the evaluation,
 * whose URL is the static base URI (xp3FuncNewTree()), a step charged
 * per node. Takes over doc. Returns the document node, or NULL after
 * recording an error.
 */
static xp3Value *
parsedDocument(xp3FuncCall *call, xmlDocPtr doc) {
    uint64_t nodes = countNodes(doc);
    xp3Tree *tree = xp3FuncNewTree(call, doc);
    xp3Value *result;

    /* The evaluation holds the tree and frees it on an error */
    if (tree == NULL)
        return(NULL);
    if (xp3FuncSteps(call, nodes) < 0)
        return(NULL);
    result = xp3ValueSingle(xp3ItemFromNode((xmlNodePtr) tree->doc));
    if (result == NULL)
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
    return(result);
}

/**
 * fn:parse-xml#1 (F&O 3.1, 14.7.1): the document node of a new tree
 * parsed from a string with libxml2, as this file says: entities
 * substituted, the internal subset honoured, nothing read from outside
 * the string (D102). The base URI of the document is the static base
 * URI and its document URI is absent (doc/DESIGN.md 4.6). The empty
 * sequence gives the empty sequence. Any parse error is FODC0006,
 * with libxml2's message; libxml2's limits on depth and entity
 * expansion apply. Reading the string counts its bytes, and the
 * result a step per node.
 *
 * @param call   the call
 * @param args   the string, xs:string?
 * @param count  1
 * @returns the document node, or NULL on error
 */
xp3Value *
xp3FnParseXml(xp3FuncCall *call, xp3Value **args, int count) {
    const xmlChar *text;
    size_t len;
    xmlDocPtr doc;

    (void) count;
    if (xp3ValueCount(args[0]) == 0)
        return(xp3ValueEmpty());
    text = xp3FuncString(args[0]);
    len = strlen((const char *) text);
    if (xp3FuncBytes(call, len) < 0)
        return(NULL);
    doc = parseBytes(call, text, len, "fn:parse-xml");
    if (doc == NULL)
        return(NULL);
    return(parsedDocument(call, doc));
}

/*
 * Text declarations
 */

static int
isSpaceChar(xmlChar c) {
    return((c == ' ') || (c == '\t') || (c == '\n') || (c == '\r'));
}

/* Move past whitespace. Returns the number of bytes skipped. */
static size_t
skipSpaces(const xmlChar *text, size_t *pos) {
    size_t start = *pos;

    while (isSpaceChar(text[*pos]))
        (*pos)++;
    return(*pos - start);
}

/*
 * Read a pseudo-attribute of a text declaration after its whitespace:
 * the name, Eq (S? '=' S?) and a value in single or double quotes.
 * Sets *value and *valueLen to the value. Returns 0, or -1 if the
 * text doesn't match.
 */
static int
readPseudoAttribute(const xmlChar *text, size_t *pos, const char *name,
                    const xmlChar **value, size_t *valueLen) {
    size_t nameLen = strlen(name);
    xmlChar quote;
    size_t start;

    if (strncmp((const char *) text + *pos, name, nameLen) != 0)
        return(-1);
    *pos += nameLen;
    skipSpaces(text, pos);
    if (text[*pos] != '=')
        return(-1);
    (*pos)++;
    skipSpaces(text, pos);
    quote = text[*pos];
    if ((quote != '"') && (quote != '\''))
        return(-1);
    (*pos)++;
    start = *pos;
    while ((text[*pos] != 0) && (text[*pos] != quote))
        (*pos)++;
    if (text[*pos] != quote)
        return(-1);
    *value = text + start;
    *valueLen = *pos - start;
    (*pos)++;
    return(0);
}

/* Whether an encoding name matches EncName (XML 1.0, 4.3.3):
 * [A-Za-z] ([A-Za-z0-9._] | '-')* */
static int
isEncName(const xmlChar *name, size_t len) {
    size_t i;

    if ((len == 0) ||
        !(((name[0] >= 'A') && (name[0] <= 'Z')) ||
          ((name[0] >= 'a') && (name[0] <= 'z'))))
        return(0);
    for (i = 1; i < len; i++) {
        xmlChar c = name[i];

        if (!(((c >= 'A') && (c <= 'Z')) || ((c >= 'a') && (c <= 'z')) ||
              ((c >= '0') && (c <= '9')) || (c == '.') || (c == '_') ||
              (c == '-')))
            return(0);
    }
    return(1);
}

/*
 * Read the text declaration at the start of an external parsed entity,
 * if there is one (XML 1.0, 4.3.1): '<?xml' VersionInfo? EncodingDecl
 * S? '?>'. The version, if there is one, must be 1.0: a later one is
 * not allowed in an entity a 1.0 document includes, as Saxon has it.
 * Sets *start to the offset of the content after it, 0 without one.
 * Returns 0, or -1 if the text starts with '<?xml' and whitespace but
 * no valid text declaration.
 */
static int
skipTextDecl(const xmlChar *text, size_t *start) {
    const xmlChar *value;
    size_t valueLen;
    size_t pos = 5;

    *start = 0;
    if ((strncmp((const char *) text, "<?xml", 5) != 0) ||
        !isSpaceChar(text[5]))
        return(0);
    skipSpaces(text, &pos);
    if (text[pos] == 'v') {
        if (readPseudoAttribute(text, &pos, "version", &value,
                                &valueLen) < 0)
            return(-1);
        if ((valueLen != 3) || (memcmp(value, "1.0", 3) != 0))
            return(-1);
        if (skipSpaces(text, &pos) == 0)
            return(-1);
    }
    if (readPseudoAttribute(text, &pos, "encoding", &value, &valueLen) < 0)
        return(-1);
    if (!isEncName(value, valueLen))
        return(-1);
    skipSpaces(text, &pos);
    if ((text[pos] != '?') || (text[pos + 1] != '>'))
        return(-1);
    *start = pos + 2;
    return(0);
}

/*
 * Move the children of the wrapper element of a fragment under the
 * document node, in order, and free the wrapper.
 */
static void
unwrap(xmlDocPtr doc) {
    xmlNodePtr wrapper = xmlDocGetRootElement(doc);
    xmlNodePtr child;

    if (wrapper == NULL)
        return;
    child = wrapper->children;
    while (child != NULL) {
        xmlNodePtr next = child->next;

        xmlUnlinkNode(child);
        /* The children of an element are never two text nodes in a
         * row, so nothing is merged */
        xmlAddChild((xmlNodePtr) doc, child);
        child = next;
    }
    xmlUnlinkNode(wrapper);
    xmlFreeNode(wrapper);
}

/**
 * fn:parse-xml-fragment#1 (F&O 3.1, 14.7.2): the document node of a
 * new tree whose children are those of a string that matches
 * extParsedEnt: an optional text declaration, then content, with
 * whitespace significant and no entity references but the predefined
 * ones. The text declaration is checked here; the content is parsed as
 * fn:parse-xml parses, inside a wrapper element that is then removed,
 * so a DOCTYPE, an undeclared entity or text that isn't well-formed is
 * FODC0006. The empty string gives a document without children, and
 * the empty sequence the empty sequence.
 *
 * @param call   the call
 * @param args   the string, xs:string?
 * @param count  1
 * @returns the document node, or NULL on error
 */
xp3Value *
xp3FnParseXmlFragment(xp3FuncCall *call, xp3Value **args, int count) {
    const char *name = "fn:parse-xml-fragment";
    size_t startLen = strlen(XP3_WRAPPER_START);
    size_t endLen = strlen(XP3_WRAPPER_END);
    const xmlChar *text;
    xmlChar *wrapped;
    size_t len;
    size_t start;
    size_t contentLen;
    xmlDocPtr doc;

    (void) count;
    if (xp3ValueCount(args[0]) == 0)
        return(xp3ValueEmpty());
    text = xp3FuncString(args[0]);
    len = strlen((const char *) text);
    if (xp3FuncBytes(call, len) < 0)
        return(NULL);
    if (skipTextDecl(text, &start) < 0) {
        xp3FuncError(call, XP3_ERR_FODC0006, "%s: the string starts with "
                     "an invalid text declaration", name);
        return(NULL);
    }
    contentLen = len - start;
    if (contentLen > SIZE_MAX - startLen - endLen - 1) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(NULL);
    }
    wrapped = xmlMalloc(startLen + contentLen + endLen + 1);
    if (wrapped == NULL) {
        xp3FuncError(call, XP3_ERR_NO_MEMORY, NULL);
        return(NULL);
    }
    memcpy(wrapped, XP3_WRAPPER_START, startLen);
    memcpy(wrapped + startLen, text + start, contentLen);
    memcpy(wrapped + startLen + contentLen, XP3_WRAPPER_END, endLen + 1);
    doc = parseBytes(call, wrapped, startLen + contentLen + endLen, name);
    xmlFree(wrapped);
    if (doc == NULL)
        return(NULL);
    unwrap(doc);
    return(parsedDocument(call, doc));
}
