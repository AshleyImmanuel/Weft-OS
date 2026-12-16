/* libFuzzer harness for the full ingress dispatch path with transmit capture
   (FZ04). The per-input entry point drives eth_dispatch_frame twice per
   input: once with the raw engine-supplied bytes and once with a repaired
   (checksummed, addressed) copy so the egress reply paths stay reachable
   under coverage-guided mutation. The same file builds as a standalone
   deterministic driver for the plain host suite; the libFuzzer engine build
   is selected with ZEFITE_LIBFUZZER and runs in CI under clang. */

#include <stdint.h>

#include "net_fuzz_wire.h"

#define FUZZ_STANDALONE_ITERATIONS 60000

static void fuzz_engine_check(int cond, const char* what) {
    if (!cond) {
        fprintf(stderr, "fuzz_dispatch_libfuzzer invariant violated: %s\n", what);
        abort();
    }
}

int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 14 || size > FUZZ_MAX_FRAME) {
        return 0;
    }

    fuzz_arp_periodic_reset();

    uint8_t buf[FUZZ_MAX_FRAME];

    memcpy(buf, data, size);
    fuzz_tx_reset();
    (void)eth_dispatch_frame(eth_get_default_registry(), &fuzz_dev, buf, size);
    fuzz_engine_check(fuzz_tx_count <= FUZZ_TX_BOUND, "raw egress bound");
    fuzz_capture_drain_socket();

    memcpy(buf, data, size);
    fuzz_revive_packet(buf, size);
    fuzz_tx_reset();
    (void)eth_dispatch_frame(eth_get_default_registry(), &fuzz_dev, buf, size);
    fuzz_engine_check(fuzz_tx_count <= FUZZ_TX_BOUND, "revived egress bound");
    fuzz_capture_drain_socket();

    return 0;
}

#ifndef ZEFITE_LIBFUZZER

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    fuzz_rng_state = 0x5A45464954454631ULL; /* "ZEFITEF1" */

    fuzz_capture_init();

    fuzz_frame_t seeds[8];
    size_t seed_count = 0;
    fuzz_build_seeds(seeds, &seed_count);

    /* Wiring gate through the exact entry point the fuzzer engine drives:
       the unmutated reply-path seeds must produce egress traffic. */
    for (size_t i = 0; i < 4; i++) {
        fuzz_tx_total_reset();
        (void)LLVMFuzzerTestOneInput(seeds[i].data, seeds[i].len);
        if (fuzz_tx_total < 1) {
            fprintf(stderr, "fuzz_dispatch_libfuzzer wiring: seed %zu produced no egress\n", i);
            abort();
        }
    }

    for (unsigned long i = 0; i < FUZZ_STANDALONE_ITERATIONS; i++) {
        const fuzz_frame_t* seed = &seeds[fuzz_rng_below(seed_count)];
        fuzz_frame_buf_t buf;
        memcpy(buf, seed->data, seed->len);
        size_t len = fuzz_mutate(buf, seed->len);
        (void)LLVMFuzzerTestOneInput(buf, len);
    }

    printf("[PASS] fuzz_dispatch_libfuzzer standalone (%u inputs, %zu seeds, "
           "raw+revived dispatch, egress captured)\n",
           (unsigned)FUZZ_STANDALONE_ITERATIONS, seed_count);

    if (fuzz_bound_sock) {
        udp_socket_close(fuzz_bound_sock);
    }

    printf("[PASS] test_net_fuzz_dispatch_libfuzzer: no crashes, hangs or bound violations\n");
    return 0;
}

#endif /* !ZEFITE_LIBFUZZER */
