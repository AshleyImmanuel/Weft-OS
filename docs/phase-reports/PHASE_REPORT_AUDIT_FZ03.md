# FZ03 — Dispatch-layer fuzzing with transmit capture

FZ01 and FZ02 fuzzed the standalone header parsers. This phase extends
fuzzing to the full ingress dispatch path: `eth_dispatch_frame` ->
`ipv4_dispatch_packet` -> ICMP/UDP/TCP RX handlers and `arp_process_packet`,
reaching the egress side effects those handlers produce (echo reply, ICMP
destination-unreachable, TCP RST, ARP reply, and the broadcast ARP request
that IPv4 egress emits on a cache miss).

## Scope

New target `tests/unit/net/test_net_fuzz_dispatch.c` with a new CTest entry
`unit_tests_fuzz_dispatch`. The device under test is registered through
`net_device_init` with a capture `net_ops->transmit` that counts and records
every egress frame, and a default route (`0.0.0.0/0`) points at that device,
so every reply path terminates in the capture instead of real hardware.

## Harness

- 8 seed frames: ICMP echo request for the device, UDP to an unbound port,
  TCP SYN to an unbound port (valid checksum), ARP request for the device
  address, TCP RST/ACK to an unbound port, UDP to a bound socket (port 5353,
  drained every iteration), IPv4 with an unregistered protocol number, and a
  frame with an unregistered ethertype.
- 60k iterations (deterministic xorshift seed `0x5A45464954454631`), ~0.6 s:
  bit flips, byte overwrites, truncation and splices, plus a revive pass every
  eighth iteration that restores a coherent checksummed IPv4 packet (fixed
  destination, TTL, DF, total length, L4 checksums) so the deep egress paths
  stay reachable under mutation.
- Oracles: no crash or hang; at most 8 egress frames per ingress packet (one
  reply plus the ARP resolution it may trigger); ARP table cleared every 64
  iterations with the capacity bound enforced inside `arp_table_insert`.
- Wiring gate: before fuzzing, the unmutated first four seeds must each
  produce at least one egress frame, so a broken harness fails fast instead
  of silently fuzzing only ingress rejects.

Seed assembly uses explicit big-endian byte writes at wire offsets. The
checksum helpers have deliberately different return conventions —
`net_checksum` and `tcp_checksum` return the raw one's-complement value while
`ipv4_header_checksum` returns a pre-swapped (`net_htons`) value — so the
seeds compute checksums with `net_checksum` over zeroed fields and store the
raw result. Packed-struct punning is not used for L3/L4 fields: struct
members would overlay offset 0 inside the Ethernet header.

## Observations recorded during bring-up (test defects, not kernel defects)

The wiring gate caught three harness errors before any fuzz iteration ran,
each worth recording because they mirror real wire-format traps:

- Storing `ipv4_header_checksum`'s pre-swapped return value through a
  big-endian writer double-swapped the field and failed RX verification.
- `net_ipv4()` returns an address in little-endian store order; writing it
  through a big-endian writer reversed the octets on the wire and would have
  failed the destination-address match.
- Struct-member writes through a union base landed inside the Ethernet
  header, and one seed under-counted its payload so `total_len` exceeded the
  frame (rejected by `ipv4_parse_header`).

No new kernel defects: the dispatch layer handled 60k mutated frames with
zero crashes, hangs or bound violations, and the FZ01 DHCP bounds hole
remains the only defect the fuzzing facility has surfaced.

## Verification

- PASS: fuzz target alone — 60k iterations across 8 seeds, exit 0, ~0.6 s.
- PASS: 143/143 CTest at this commit (142 prior plus the new
  `unit_tests_fuzz_dispatch` entry).
- Test-only change: no kernel source modified, so the FZ01 kernel
  determinism pair and guest boot remain valid; CI runs the new target
  under the ASan+UBSan job on Linux gcc (result recorded in the FINDINGS
  note).

## Limits

- Same as FZ01/FZ02: deterministic seeded mutation, not coverage-guided;
  60k iterations is a smoke budget. Stateful TCP connection handling
  (handshake state machine beyond RST emission) is not exercised: the seeds
  only reach the RST and socket-delivery paths. The egress capture records
  frames but does not parse them; asserting on reply contents (for example
  that the echo reply mirrors the identifier) is future work.
