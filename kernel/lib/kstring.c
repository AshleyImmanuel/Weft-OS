#include "zefite/kstring.h"

void *kmemset(void *dest, int c, size_t n) {
    uint8_t *p = (uint8_t *)dest;
    uint8_t val = (uint8_t)c;

    if (dest == NULL) {
        return NULL;
    }

    /* Word-align destination to 8 bytes */
    while (n > 0 && ((uintptr_t)p & 7) != 0) {
        *p++ = val;
        n--;
    }

    /* Fast 64-bit quadword fill */
    if (n >= 8) {
        uint64_t val64 = (uint64_t)val;
        val64 |= (val64 << 8);
        val64 |= (val64 << 16);
        val64 |= (val64 << 32);

        uint64_t *p64 = (uint64_t *)p;
        while (n >= 8) {
            *p64++ = val64;
            n -= 8;
        }
        p = (uint8_t *)p64;
    }

    /* Remaining trailing bytes */
    while (n > 0) {
        *p++ = val;
        n--;
    }

    return dest;
}

void *kmemcpy(void *dest, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dest;
    const uint8_t *s = (const uint8_t *)src;

    if (dest == NULL || src == NULL || d == s || n == 0) {
        return dest;
    }

    /* Fast path: if both pointers have identical 8-byte alignment */
    if ((((uintptr_t)d ^ (uintptr_t)s) & 7) == 0) {
        while (n > 0 && ((uintptr_t)d & 7) != 0) {
            *d++ = *s++;
            n--;
        }
        uint64_t *d64 = (uint64_t *)d;
        const uint64_t *s64 = (const uint64_t *)s;
        while (n >= 8) {
            *d64++ = *s64++;
            n -= 8;
        }
        d = (uint8_t *)d64;
        s = (const uint8_t *)s64;
    }

    /* Remaining trailing bytes */
    while (n > 0) {
        *d++ = *s++;
        n--;
    }

    return dest;
}

void *kmemmove(void *dest, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dest;
    const uint8_t *s = (const uint8_t *)src;

    if (dest == NULL || src == NULL || d == s || n == 0) {
        return dest;
    }

    if (d < s) {
        return kmemcpy(dest, src, n);
    } else {
        d += n;
        s += n;

        if ((((uintptr_t)d ^ (uintptr_t)s) & 7) == 0) {
            while (n > 0 && ((uintptr_t)d & 7) != 0) {
                *--d = *--s;
                n--;
            }
            uint64_t *d64 = (uint64_t *)d;
            const uint64_t *s64 = (const uint64_t *)s;
            while (n >= 8) {
                *--d64 = *--s64;
                n -= 8;
            }
            d = (uint8_t *)d64;
            s = (const uint8_t *)s64;
        }

        while (n > 0) {
            *--d = *--s;
            n--;
        }
    }
    return dest;
}

int kmemcmp(const void *s1, const void *s2, size_t n) {
    const uint8_t *p1 = (const uint8_t *)s1;
    const uint8_t *p2 = (const uint8_t *)s2;

    if (s1 == NULL || s2 == NULL) {
        return (s1 == s2) ? 0 : (s1 ? 1 : -1);
    }

    while (n > 0) {
        if (*p1 != *p2) {
            return (int)(*p1) - (int)(*p2);
        }
        p1++;
        p2++;
        n--;
    }
    return 0;
}

void *kmemchr(const void *s, int c, size_t n) {
    const uint8_t *p = (const uint8_t *)s;
    uint8_t ch = (uint8_t)c;

    if (s == NULL) return NULL;

    while (n > 0) {
        if (*p == ch) {
            return (void *)(uintptr_t)p;
        }
        p++;
        n--;
    }
    return NULL;
}

size_t kstrlen(const char *str) {
    if (str == NULL) return 0;
    size_t len = 0;
    while (str[len] != '\0') {
        len++;
    }
    return len;
}

int kstrcmp(const char *s1, const char *s2) {
    if (s1 == NULL || s2 == NULL) {
        return (s1 == s2) ? 0 : (s1 ? 1 : -1);
    }
    while (*s1 && (*s1 == *s2)) {
        s1++;
        s2++;
    }
    return (int)((uint8_t)*s1) - (int)((uint8_t)*s2);
}

int kstrncmp(const char *s1, const char *s2, size_t n) {
    if (n == 0) return 0;
    if (s1 == NULL || s2 == NULL) {
        return (s1 == s2) ? 0 : (s1 ? 1 : -1);
    }
    while (n > 0 && *s1 && (*s1 == *s2)) {
        s1++;
        s2++;
        n--;
    }
    if (n == 0) {
        return 0;
    }
    return (int)((uint8_t)*s1) - (int)((uint8_t)*s2);
}

char *kstrcpy(char *dest, const char *src) {
    if (dest == NULL || src == NULL) return dest;
    char *ret = dest;
    while ((*dest++ = *src++) != '\0') {
    }
    return ret;
}

char *kstrncpy(char *dest, const char *src, size_t n) {
    if (dest == NULL || src == NULL) return dest;
    char *ret = dest;
    while (n > 0 && (*src != '\0')) {
        *dest++ = *src++;
        n--;
    }
    while (n > 0) {
        *dest++ = '\0';
        n--;
    }
    return ret;
}

size_t kstrlcpy(char *dest, const char *src, size_t size) {
    if (src == NULL) {
        if (dest && size > 0) dest[0] = '\0';
        return 0;
    }
    size_t slen = kstrlen(src);
    if (dest != NULL && size > 0) {
        size_t copy_len = (slen >= size) ? size - 1 : slen;
        kmemcpy(dest, src, copy_len);
        dest[copy_len] = '\0';
    }
    return slen;
}

size_t kstrlcat(char *dest, const char *src, size_t size) {
    if (dest == NULL || src == NULL) return 0;
    size_t dlen = kstrlen(dest);
    size_t slen = kstrlen(src);

    if (dlen >= size) {
        return size + slen;
    }

    size_t copy_len = size - dlen - 1;
    if (copy_len > slen) {
        copy_len = slen;
    }

    kmemcpy(dest + dlen, src, copy_len);
    dest[dlen + copy_len] = '\0';
    return dlen + slen;
}

char *kstrchr(const char *s, int c) {
    if (s == NULL) return NULL;
    char ch = (char)c;
    while (*s != '\0') {
        if (*s == ch) return (char *)(uintptr_t)s;
        s++;
    }
    return (ch == '\0') ? (char *)(uintptr_t)s : NULL;
}

char *kstrrchr(const char *s, int c) {
    if (s == NULL) return NULL;
    char ch = (char)c;
    const char *last = NULL;
    while (*s != '\0') {
        if (*s == ch) last = s;
        s++;
    }
    if (ch == '\0') return (char *)(uintptr_t)s;
    return (char *)(uintptr_t)last;
}

/* Helper for kvsnprintf integer rendering */
static int emit_uint64(char *buf, size_t size, size_t *pos, uint64_t val, int base, bool uppercase) {
    char tmp[65];
    int digits = 0;
    const char *chars = uppercase ? "0123456789ABCDEF" : "0123456789abcdef";

    if (val == 0) {
        tmp[digits++] = '0';
    } else {
        while (val > 0) {
            tmp[digits++] = chars[val % (uint64_t)base];
            val /= (uint64_t)base;
        }
    }

    int written = digits;
    while (digits > 0) {
        char ch = tmp[--digits];
        if (buf && *pos + 1 < size) {
            buf[*pos] = ch;
        }
        (*pos)++;
    }
    return written;
}

int kvsnprintf(char *buf, size_t size, const char *fmt, va_list args) {
    size_t pos = 0;

    if (fmt == NULL) {
        if (buf && size > 0) buf[0] = '\0';
        return 0;
    }

    while (*fmt != '\0') {
        if (*fmt != '%') {
            if (buf && pos + 1 < size) {
                buf[pos] = *fmt;
            }
            pos++;
            fmt++;
            continue;
        }

        fmt++; /* skip '%' */
        if (*fmt == '%') {
            if (buf && pos + 1 < size) {
                buf[pos] = '%';
            }
            pos++;
            fmt++;
            continue;
        }

        /* Check for length modifiers */
        bool is_long = false;
        bool is_long_long = false;
        if (*fmt == 'l') {
            fmt++;
            if (*fmt == 'l') {
                is_long_long = true;
                fmt++;
            } else {
                is_long = true;
            }
        }

        switch (*fmt) {
            case 's': {
                const char *s = va_arg(args, const char *);
                if (s == NULL) s = "(null)";
                while (*s != '\0') {
                    if (buf && pos + 1 < size) {
                        buf[pos] = *s;
                    }
                    pos++;
                    s++;
                }
                break;
            }
            case 'c': {
                char c = (char)va_arg(args, int);
                if (buf && pos + 1 < size) {
                    buf[pos] = c;
                }
                pos++;
                break;
            }
            case 'd':
            case 'i': {
                int64_t val;
                if (is_long_long || is_long) {
                    val = (int64_t)va_arg(args, int64_t);
                } else {
                    val = (int64_t)va_arg(args, int);
                }
                if (val < 0) {
                    if (buf && pos + 1 < size) {
                        buf[pos] = '-';
                    }
                    pos++;
                    val = -val;
                }
                emit_uint64(buf, size, &pos, (uint64_t)val, 10, false);
                break;
            }
            case 'u': {
                uint64_t val;
                if (is_long_long || is_long) {
                    val = va_arg(args, uint64_t);
                } else {
                    val = (uint64_t)va_arg(args, unsigned int);
                }
                emit_uint64(buf, size, &pos, val, 10, false);
                break;
            }
            case 'x': {
                uint64_t val;
                if (is_long_long || is_long) {
                    val = va_arg(args, uint64_t);
                } else {
                    val = (uint64_t)va_arg(args, unsigned int);
                }
                emit_uint64(buf, size, &pos, val, 16, false);
                break;
            }
            case 'X': {
                uint64_t val;
                if (is_long_long || is_long) {
                    val = va_arg(args, uint64_t);
                } else {
                    val = (uint64_t)va_arg(args, unsigned int);
                }
                emit_uint64(buf, size, &pos, val, 16, true);
                break;
            }
            case 'p': {
                uintptr_t val = (uintptr_t)va_arg(args, void *);
                if (buf && pos + 1 < size) buf[pos] = '0';
                pos++;
                if (buf && pos + 1 < size) buf[pos] = 'x';
                pos++;
                emit_uint64(buf, size, &pos, (uint64_t)val, 16, false);
                break;
            }
            default:
                if (buf && pos + 1 < size) {
                    buf[pos] = *fmt;
                }
                pos++;
                break;
        }
        fmt++;
    }

    if (buf && size > 0) {
        if (pos < size) {
            buf[pos] = '\0';
        } else {
            buf[size - 1] = '\0';
        }
    }

    return (int)pos;
}

int ksnprintf(char *buf, size_t size, const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    int ret = kvsnprintf(buf, size, fmt, args);
    va_end(args);
    return ret;
}

#if !defined(ZEFITE_HOST_TEST)
void *memset(void *dest, int c, size_t n) {
    return kmemset(dest, c, n);
}

void *memcpy(void *dest, const void *src, size_t n) {
    return kmemcpy(dest, src, n);
}
#endif

