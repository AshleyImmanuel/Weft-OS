# FZ01 — Deterministic mutation fuzzing for the DNS and DHCP packet parsers

NT03 closed with "full packet-parser fuzzing remains open". This phase
establishes a reproducible fuzzing facility for the two hardened parser
surfaces — `dns_decode_qname`, `dns_parse_response` and the DHCP client packet
processing (`dhcp_client_process_offer` / `dhcp_client_process_ack` /
`dhcp_client_process_packet`) — as a regular CTest target, and fixes the one
defect the harness exposed.

## Harness design (tests/unit/net/test_net_fuzz.c)

- Deterministic xorshift64 PRNG with a fixed seed constant: the corpus,
  mutation choices and iteration counts are identical on every run, so any
  failure is reproducible (the report line names target, iteration index and
  the PRNG state at iteration start).
- Seed corpora: eight DNS packets (valid A response with compression pointer,
  inline answer, two questions, truncated header, unterminated name,
  self-referencing pointer cycle, NXDOMAIN, maximum-length label) and five
  DHCP packets (valid ACK, OFFER, NAK, truncated TLV, pad-heavy options) built
  through the real `dhcp_packet_t` layout.
- Mutations per iteration (1-4): bit flips, byte overwrites, truncation,
  splices, DNS compression-pointer injection.
- Oracles beyond crash detection: `dns_decode_qname` EOK implies a
  NUL-terminated name and an end offset within the packet; a DHCP ACK accepted
  leaves `state == DHCP_STATE_BOUND` with a valid lease, a NAK leaves
  `DHCP_STATE_INIT` with an invalid lease; payloads beyond
  `sizeof(dhcp_packet_t)` must be rejected with `-EINVAL`.
- 100k iterations per target, ~0.6 s total on the host; the target also runs
  under the CI ASan+UBSan job, which builds every host test target.

## Defect found and fixed

`dhcp_client_process_offer` and `dhcp_client_process_ack` computed the option
area as `len - base` and scanned `pkt->options` for that many bytes with no
upper bound on `len`. Any caller passing `len > sizeof(dhcp_packet_t)` — a
plausible future UDP RX dispatcher, since RFC 2131 payloads are not bounded by
the struct — reads past the caller's packet memory. No live kernel path does
today (DHCP ingress is netcli-driven), so this was a public-API contract hole,
not a reachable bug. Both entry points now reject `len > sizeof(dhcp_packet_t)`
with `-EINVAL`; deterministic regression asserts were added to
`test_nt03_dns_truncation_and_dhcp_lease_expiry` and the fuzzer exercises the
class on every sixteenth DHCP iteration.

## Harness defects found during development (fixed before landing)

- A truncation to a one-byte packet made the pointer-injection mutation
  compute `% 0` (SIGFPE); the mutation is now guarded.
- DHCP seeds (544 bytes) were copied into 512-byte seed buffers, corrupting
  32 bytes past the array — caught as a segfault after a clean PASS run; the
  packet cap is now 640 bytes.

Both were harness bugs, not kernel bugs; the 200k-iteration clean run happened
only after they were fixed.

## Verification

- PASS: 142/142 CTest at this commit (was 141; `unit_tests_fuzz_net` added),
  including the fuzz target and the extended NT03 suite.
- PASS: fuzz target alone — 200k iterations, exit 0, ~0.6 s.
- PASS: kernel rebuild determinism pair `5E53F18D`/`5E53F18D`
  (`zefite_kernel.bin`), `132FBB9F`/`132FBB9F` (`BOOTX64.EFI`).
- PASS: guest boot on the new kernel — firmware handoff accepted, `/etc/version`
  read from the read-only live root, disposable disk digest preserved; live USB
  image SHA-256 parity held.
- CI additionally runs the fuzz target under ASan+UBSan on Linux gcc; result
  recorded in the FINDINGS note after the run.

## Limits

- The fuzzer is deterministic seeded mutation, not coverage-guided; libFuzzer
  integration needs a clang-based CI job and stays open, as does fuzzing the
  remaining parsers (IPv4/TCP/ARP/Ethernet, filesystem).
- The DHCP client is exercised with a fresh client per iteration; multi-step
  stateful sequences (DISCOVER to OFFER to REQUEST to ACK chains) are covered
  by the unit tests, not the fuzzer.
- 200k iterations is a smoke budget, not an exhaustive search.
