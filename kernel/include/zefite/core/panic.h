#ifndef ZEFITE_CORE_PANIC_H
#define ZEFITE_CORE_PANIC_H

#include "zefite/types.h"
#include "zefite/arch/x86_64/idt.h"

#define PANIC_MAX_BACKTRACE_FRAMES 16

void kpanic(const char *message);
void kpanic_with_frame(const char *message, const struct interrupt_frame *frame);
void kassert_failed(const char *expr, const char *file, int line);
void kpanic_dump_backtrace(uint64_t rbp_start, size_t max_depth);

#define KASSERT(expr) \
    do { \
        if (!(expr)) { \
            kassert_failed(#expr, __FILE__, __LINE__); \
        } \
    } while (0)

#if defined(ZEFITE_HOST_TEST)
typedef void (*panic_test_hook_fn)(const char *message);
void kpanic_set_test_hook(panic_test_hook_fn hook);
#endif

#endif /* ZEFITE_CORE_PANIC_H */
