#ifndef ZEFITE_LIB_KSTRING_H
#define ZEFITE_LIB_KSTRING_H

#include "zefite/types.h"
#include <stdarg.h>

/* Memory manipulation primitives */
void *kmemset(void *dest, int c, size_t n);
void *kmemcpy(void *dest, const void *src, size_t n);
void *kmemmove(void *dest, const void *src, size_t n);
int   kmemcmp(const void *s1, const void *s2, size_t n);
void *kmemchr(const void *s, int c, size_t n);

/* String manipulation primitives */
size_t kstrlen(const char *str);
int    kstrcmp(const char *s1, const char *s2);
int    kstrncmp(const char *s1, const char *s2, size_t n);
char  *kstrcpy(char *dest, const char *src);
char  *kstrncpy(char *dest, const char *src, size_t n);
size_t kstrlcpy(char *dest, const char *src, size_t size);
size_t kstrlcat(char *dest, const char *src, size_t size);
char  *kstrchr(const char *s, int c);
char  *kstrrchr(const char *s, int c);

/* Formatted string generation */
int ksnprintf(char *buf, size_t size, const char *fmt, ...);
int kvsnprintf(char *buf, size_t size, const char *fmt, va_list args);

#if !defined(ZEFITE_HOST_TEST)
void *memset(void *dest, int c, size_t n);
void *memcpy(void *dest, const void *src, size_t n);
#endif

#endif /* ZEFITE_LIB_KSTRING_H */
