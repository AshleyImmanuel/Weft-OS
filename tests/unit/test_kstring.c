#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <assert.h>
#include "zefite/kstring.h"

static void test_kmemset(void) {
    uint8_t buf[64];
    kmemset(buf, 0xAA, sizeof(buf));
    for (size_t i = 0; i < sizeof(buf); i++) {
        assert(buf[i] == 0xAA);
    }
    printf("[PASS] test_kmemset\n");
}

static void test_kmemcpy(void) {
    const char src[] = "Zefite OS Freestanding Test";
    char dst[32];
    kmemset(dst, 0, sizeof(dst));
    kmemcpy(dst, src, sizeof(src));
    assert(kstrcmp(dst, src) == 0);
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

    printf("[PASS] test_kstring_ops\n");
}

int main(void) {
    printf("Running Zefite OS Unit Tests: kstring\n");
    test_kmemset();
    test_kmemcpy();
    test_kmemmove_overlap();
    test_kstring_ops();
    printf("All kstring unit tests passed successfully!\n");
    return 0;
}
