/*
 * out.c - writing text and numbers
 */

#include <stdarg.h>
#include <stdio.h>

#include "out.h"

void out_str(FILE *fp, const char *s)
{
    fputs(s, fp);
}

void out_numw(FILE *fp, unsigned long n, int width)
{
    char buf[12];
    char *p = buf + sizeof buf;

    *--p = '\0';
    do {
        *--p = (char)('0' + (int)(n % 10));
        n /= 10;
        width--;
    } while (n != 0);
    while (width-- > 0)
        fputc(' ', fp);
    fputs(p, fp);
}

void out_num0(FILE *fp, unsigned long n, int width)
{
    const char *s = num_text(n);
    int len = 0;

    while (s[len] != '\0')
        len++;
    while (width-- > len)
        fputc('0', fp);
    fputs(s, fp);
}

const char *num_text(unsigned long n)
{
    static char buf[12];
    char *p = buf + sizeof buf;

    *--p = '\0';
    do {
        *--p = (char)('0' + (int)(n % 10));
        n /= 10;
    } while (n != 0);
    return p;
}

void out_num(FILE *fp, unsigned long n)
{
    out_numw(fp, n, 0);
}

void out_hex2(FILE *fp, unsigned char b)
{
    static const char digits[] = "0123456789ABCDEF";

    fputc(digits[b >> 4], fp);
    fputc(digits[b & 15], fp);
}

void out_error(const char *first, ...)
{
    va_list ap;
    const char *s;

    fflush(stdout);
    fputs("fdimg: ", stderr);
    va_start(ap, first);
    for (s = first; s != NULL; s = va_arg(ap, const char *))
        fputs(s, stderr);
    va_end(ap);
    fputc('\n', stderr);
}
