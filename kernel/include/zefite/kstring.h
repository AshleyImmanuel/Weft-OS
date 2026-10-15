#ifndef ZEFITE_KSTRING_H
#define ZEFITE_KSTRING_H

#include "zefite/types.h"

void *kmemset(void *dest, int c, size_t n);
void *kmemcpy(void *dest, const void *src, size_t n);
void *kmemmove(void *dest, const void *src, size_t n);
int   kmemcmp(const void *s1, const void *s2, size_t n);

size_t kstrlen(const char *str);
int    kstrcmp(const char *s1, const char *s2);
int    kstrncmp(const char *s1, const char *s2, size_t n);
char  *kstrcpy(char *dest, const char *src);
char  *kstrncpy(char *dest, const char *src, size_t n);

#endif /* ZEFITE_KSTRING_H */
