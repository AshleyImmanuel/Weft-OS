#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <assert.h>
#include "zefite/kstring.h"

static void test_kmemset(void) {
    uint8_t buf[128];
    for (size_t offset = 0; offset < 8; offset++) {
        for (size_t len = 0; len < 64; len++) {
            memset(buf, 0x55, sizeof(buf));
            kmemset(buf + offset, 0xAA, len);
            for (size_t i = 0; i < offset; i++) {
                assert(buf[i] == 0x55);
            }
            for (size_t i = 0; i < len; i++) {
                assert(buf[offset + i] == 0xAA);
            }
            for (size_t i = offset + len; i < sizeof(buf); i++) {
                assert(buf[i] == 0x55);
            }
        }
    }
    printf("[PASS] test_kmemset\n");
}

static void test_kmemcpy(void) {
    uint8_t src[128];
    uint8_t dst[128];
    for (size_t i = 0; i < sizeof(src); i++) {
        src[i] = (uint8_t)(i + 1);
    }

    for (size_t s_off = 0; s_off < 8; s_off++) {
        for (size_t d_off = 0; d_off < 8; d_off++) {
            for (size_t len = 0; len < 64; len++) {
                memset(dst, 0, sizeof(dst));
                kmemcpy(dst + d_off, src + s_off, len);
                assert(memcmp(dst + d_off, src + s_off, len) == 0);
            }
        }
    }
    printf("[PASS] test_kmemcpy\n");
}

static void test_kmemmove_overlap(void) {
    char buf[32] = "0123456789";

    /* Overlapping copy: dest > src (shift right) */
    kmemmove(buf + 2, buf, 8);
    assert(buf[0] == '0' && buf[1] == '1');
    assert(buf[2] == '0' && buf[3] == '1' && buf[4] == '2');

    /* Overlapping copy: dest < src (shift left) */
    char buf2[32] = "0123456789";
    kmemmove(buf2, buf2 + 2, 8);
    assert(buf2[0] == '2' && buf2[1] == '3');

    printf("[PASS] test_kmemmove_overlap\n");
}

static void test_kstring_ops(void) {
    assert(kstrlen("hello") == 5);
    assert(kstrlen("") == 0);

    assert(kstrcmp("abc", "abc") == 0);
    assert(kstrcmp("abc", "abd") < 0);
    assert(kstrcmp("abd", "abc") > 0);

    assert(kstrncmp("abcdef", "abcxyz", 3) == 0);
    assert(kstrncmp("abcdef", "abcxyz", 4) != 0);

    char dst[16];
    kstrcpy(dst, "test");
    assert(kstrcmp(dst, "test") == 0);

    kstrncpy(dst, "longstring", 4);
    dst[4] = '\0';
    assert(kstrcmp(dst, "long") == 0);

    /* Safe BSD strlcpy / strlcat */
    char sbuf[8];
    size_t slen = kstrlcpy(sbuf, "Hello, World!", sizeof(sbuf));
    assert(slen == 13);
    assert(kstrcmp(sbuf, "Hello, ") == 0);
    assert(sbuf[7] == '\0');

    slen = kstrlcat(sbuf, "123", sizeof(sbuf));
    assert(slen == 10);
    assert(kstrcmp(sbuf, "Hello, ") == 0); /* already at max capacity */

    char sbuf2[16];
    kstrlcpy(sbuf2, "Zefite", sizeof(sbuf2));
    kstrlcat(sbuf2, "OS", sizeof(sbuf2));
    assert(kstrcmp(sbuf2, "ZefiteOS") == 0);

    /* Search helpers */
    assert(kstrchr("foobar", 'b') != NULL);
    assert(kstrchr("foobar", 'z') == NULL);
    assert(kstrrchr("foobar_bar", 'b') != NULL);
    assert(kmemchr("abc\0def", 'd', 7) != NULL);

    printf("[PASS] test_kstring_ops\n");
}

static void test_ksnprintf(void) {
    char out[128];
    int n = ksnprintf(out, sizeof(out), "Kernel %s TID=%d hex=%x ptr=%p", "Zefite", 42, 0xABCD, (void *)0x1000);
    assert(n > 0);
    assert(strstr(out, "Zefite") != NULL);
    assert(strstr(out, "TID=42") != NULL);
    assert(strstr(out, "hex=abcd") != NULL);
    assert(strstr(out, "ptr=0x1000") != NULL);

    /* Truncation test */
    char tiny[6];
    n = ksnprintf(tiny, sizeof(tiny), "123456789");
    assert(n == 9);
    assert(strcmp(tiny, "12345") == 0);

    printf("[PASS] test_ksnprintf\n");
}

int main(void) {
    printf("Running Zefite OS Unit Tests: kstring (Production Suite)\n");
    test_kmemset();
    test_kmemcpy();
    test_kmemmove_overlap();
    test_kstring_ops();
    test_ksnprintf();
    printf("All kstring unit tests passed successfully!\n");
    return 0;
}
