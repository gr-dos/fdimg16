/*
 * out.h - writing text and numbers (libc16 has no printf)
 */

#ifndef OUT_H
#define OUT_H

#include <stdio.h>

void out_str(FILE *fp, const char *s);
void out_num(FILE *fp, unsigned long n);
/* n right-aligned in at least `width` columns */
void out_numw(FILE *fp, unsigned long n, int width);
/* n in at least `width` digits, with leading zeros */
void out_num0(FILE *fp, unsigned long n, int width);
/* n in decimal, in a buffer of its own that the next call reuses */
const char *num_text(unsigned long n);
/* two hexadecimal digits */
void out_hex2(FILE *fp, unsigned char b);

/* "fdimg: " and the strings up to a null pointer, then a newline, on
 * standard error. */
void out_error(const char *first, ...);

#endif
