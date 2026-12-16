# FZ04 — Coverage-guided fuzzing for the dispatch path (libFuzzer)

FZ01 through FZ03 fuzzed the network stack with deterministic seeded
mutation. This phase closes the last listed fuzzing gap by adding a
coverage-guided engine run: a libFuzzer harness drives the same ingress and
egress dispatch path FZ03 exercises, under clang with
`-fsanitize=fuzzer,address,undefined` in CI.

## Harness

New file `tests/unit/net/fuzz_net_dispatch_libfuzzer.c` exposes
`LLVMFuzzerTestOneInput`, which dispatches each engine-supplied input through
`eth_dispatch_frame` twice: once with the raw bytes, and once with a repaired
copy (`fuzz_revive_packet` forces a coherent IPv4 packet with valid
checksums, destination `10.0.0.5`, TTL and DF), because checksum-protected
inputs are the classic coverage-guided blind spot. Per-input oracles carry
over from FZ03: at most 8 egress frames per dispatch through the capture
device, the bound socket drained every input, and the ARP table cleared
every 64 inputs.

The shared harness pieces (seed frames, capture device, revive and mutation
helpers) moved from the FZ03 test into `tests/unit/net/net_fuzz_wire.h`, so
both drivers use one copy. The FZ03 test's behavior is unchanged: identical
PASS output and the same deterministic iteration stream.

Two build modes come from one file:

- `fuzz_dispatch_standalone` (default host suite): a deterministic driver
  runs 60k mutated seed inputs through `LLVMFuzzerTestOneInput` with a
  wiring gate that requires the unmutated reply-path seeds to produce
  egress. This verifies the per-input logic locally under gcc; the libFuzzer
  engine itself cannot run here.
- `fuzz_dispatch_libfuzzer` (`-DZEFITE_ENABLE_LIBFUZZER=ON`): the engine
  build, run only by the new CI job (`-runs=200000 -max_total_time=180
  -max_len=640`), because the fuzzer runtime owns `main()` and that
  configuration builds and tests only this target.

## CI

`sanitizers-and-static-analysis.yml` gains a `libfuzzer-dispatch` job on
ubuntu-24.04: configure with clang, ASan+UBSan in the global C flags, and
`-fsanitize=fuzzer` scoped to the engine target only — in the global flags
the fuzzer runtime's own `main()` breaks CMake's compiler check with a
duplicate-symbol link. The job builds only `fuzz_dispatch_libfuzzer` and
runs it through ctest (`-runs=200000 -max_total_time=180 -max_len=640`).
A failure prints the offending input and reproduces locally with the
standalone driver plus the deterministic seeds, or with libFuzzer itself
where clang is available.

## Verification

- PASS: `fuzz_dispatch_standalone` alone — 60k inputs, exit 0, ~1 s.
- PASS: `unit_tests_fuzz_dispatch` (refactored onto the shared header) —
  identical output to the FZ03 landing.
- PASS: 144/144 CTest at this commit (143 prior plus
  `fuzz_dispatch_standalone`).
- PASS: `-DZEFITE_ENABLE_LIBFUZZER=ON` configure registers
  `fuzz_dispatch_libfuzzer` (registration checked locally; the engine build
  and run are verified by the new CI job).
- Test- and CI-only change: no kernel source modified, so the FZ01 kernel
  determinism pair and guest boot remain valid.

## Limits

- The engine run lives in CI only; local coverage-guided reproduction needs
  clang. The deterministic seeds and the standalone driver bound most
  regressions locally, but an engine-found crash input must be re-run under
  clang/libFuzzer.
- 200k engine runs (or 180 s) per CI invocation is a smoke budget, not a
  sustained campaign; longer runs belong in scheduled workflows.
- The egress capture still does not parse replies; asserting on reply
  contents remains future work.
