/**
 * @file
 *
 * @brief Converting doubles and floats to and from strings (internal)
 *
 * @copyright Copyright (C) 2026 Antonio Nešić (nesic.antonio@gmail.com).
 * See COPYING for the status of this software.
 *
 * @author Antonio Nešić (nesic.antonio@gmail.com)
 */

#ifndef XP3_XP3DOUBLE_H
#define XP3_XP3DOUBLE_H

#include <libxml/xmlstring.h>

double
xp3DoubleNaN(void);

int
xp3DoubleParse(const char *str, double *value);

int
xp3FloatParse(const char *str, float *value);

xmlChar *
xp3DoubleToString(double value);

xmlChar *
xp3FloatToString(float value);

/* Room for the digits of xp3DoubleShortestDigits() and their NUL */
#define XP3_SHORTEST_DIGITS_BUF 32

int
xp3DoubleShortestDigits(double value, int isFloat, char *digits,
                        int *exponent);

#endif /* XP3_XP3DOUBLE_H */
