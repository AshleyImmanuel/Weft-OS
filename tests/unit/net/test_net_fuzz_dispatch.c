/* Deterministic mutation fuzzing of the full ingress dispatch path with
   transmit capture (FZ03). Shared harness pieces live in net_fuzz_wire.h. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "net_fuzz_wire.h"

#define FUZZ_DISPATCH_ITERATIONS 60000

#define TEST_ASSERT(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "Assertion failed: %s at %s:%d\n", #cond, __FILE__, __LINE__); \
        abort(); \
    } \
} while(0)

static uint64_t fuzz_iter_start_state;
static const char* fuzz_current_target;
static unsigned long fuzz_current_iter;

static void fuzz_fail_report(void) {
    fprintf(stderr, "fuzz failure: target=%s iteration=%lu prng_state_at_iter_start=0x%016llx\n",
            fuzz_current_target, fuzz_current_iter,
            (unsigned long long)fuzz_iter_start_state);
}

#define FUZZ_ASSERT_INV(cond) do { \
    if (!(cond)) { \
        fuzz_fail_report(); \
        TEST_ASSERT(cond); \
    } \
} while(0)

static void fuzz_dispatch_once(const fuzz_frame_t* seed) {
    fuzz_arp_periodic_reset();

    fuzz_frame_buf_t buf;
    size_t len = seed->len;
    memcpy(buf, seed->data, len);
    len = fuzz_mutate(buf, len);

    /* Every eighth iteration: coherent checksums and addresses so the deep
       egress paths (echo reply, RST, unreachable, ARP reply) stay reachable. */
    if ((fuzz_rng_next() % 8) == 0) {
        fuzz_revive_packet(buf, len);
    }

    fuzz_tx_reset();
    (void)eth_dispatch_frame(eth_get_default_registry(), &fuzz_dev,
                             buf, len);

    /* One ingress packet triggers at most a reply, an ARP request for its
       next hop and one queued-frame retry at the egress layer. */
    FUZZ_ASSERT_INV(fuzz_tx_count <= FUZZ_TX_BOUND);

    fuzz_capture_drain_socket();
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    fuzz_rng_state = 0x5A45464954454631ULL; /* "ZEFITEF1" */

    fuzz_capture_init();

    fuzz_frame_t seeds[8];
    size_t seed_count = 0;
    fuzz_build_seeds(seeds, &seed_count);

    /* Wiring sanity: an unmutated seed set must produce egress traffic
       (echo reply, RST, unreachable, ARP reply). */
    fuzz_current_target = "wiring";
    for (size_t i = 0; i < 4; i++) {
        fuzz_current_iter = (unsigned long)i;
        fuzz_iter_start_state = fuzz_rng_state;
        fuzz_tx_reset();
        (void)eth_dispatch_frame(eth_get_default_registry(), &fuzz_dev,
                                 seeds[i].data, seeds[i].len);
        FUZZ_ASSERT_INV(fuzz_tx_count >= 1);
    }

    fuzz_current_target = "dispatch";
    for (unsigned long i = 0; i < FUZZ_DISPATCH_ITERATIONS; i++) {
        fuzz_current_iter = i;
        fuzz_iter_start_state = fuzz_rng_state;
        fuzz_dispatch_once(&seeds[fuzz_rng_below(seed_count)]);
    }
    printf("[PASS] fuzz_dispatch (%u iterations, %zu seeds, egress captured)\n",
           (unsigned)FUZZ_DISPATCH_ITERATIONS, seed_count);

    if (fuzz_bound_sock) {
        udp_socket_close(fuzz_bound_sock);
    }

    printf("[PASS] test_net_fuzz_dispatch: no crashes, hangs or bound violations\n");
    return 0;
}
