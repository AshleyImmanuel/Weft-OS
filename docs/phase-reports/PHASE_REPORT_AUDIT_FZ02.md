# FZ02 — Mutation fuzzing for the Ethernet, ARP, IPv4, UDP and TCP header parsers

FZ01 established the deterministic fuzzing facility for the DNS/DHCP decoders.
This phase extends the same target (`tests/unit/net/test_net_fuzz.c`) to the
remaining network-stack header parsers: `eth_parse_header`,
`arp_process_packet`, `ipv4_parse_header`, `udp_parse_packet` and
`tcp_parse_segment`.

## Scope

Header parse/validate layer only. The dispatch layer
(`eth_dispatch_frame`, `ipv4_dispatch_packet`, socket RX paths) can invoke
handlers with transmit side effects (ICMP unreachable, TCP RST generation) and
is covered by the existing unit tests with controlled setups; fuzzing it
requires a transmit-capture harness and stays open.

ARP processing runs with a NULL device (the same pattern as the ARP unit
tests), so the reply-transmit path is skipped and the fuzz call is
side-effect-free apart from table learning; the shared ARP table is cleared
every 64 iterations and its `count <= ARP_TABLE_CAPACITY` bound is asserted
after every call.

## Harness additions

- 24 new seed packets: five Ethernet frames (broadcast/unicast/multicast
  destinations, IPv4/ARP/IPv6 ethertypes, zero and one-byte payloads), five
  ARP packets (request for us, request for others, reply, broadcast-sender
  rejection, truncation), five IPv4 headers (valid UDP and ICMP,
  IHL-with-options, more-fragments flag, truncation — all with correct
  checksums via `ipv4_header_checksum`), four UDP headers (valid with and
  without payload, zero length, truncation) and five TCP segments (bare SYN,
  options-plus-payload, RST/ACK, zero data offset, truncation).
- 60k iterations per target (300k added; 500k total per run across the seven
  targets, ~0.7 s).
- Wire structs are dereferenced through a union base so packed-struct member
  accesses stay well-aligned under UBSan.
- Oracles: no crash; on EOK the parser's payload pointer and length must lie
  inside the input buffer (Ethernet pins the exact 14-byte split; TCP pins
  `offset + payload_len == len`; ARP pins the table capacity bound).

## Result

No new defects: seven targets, 500k mutated inputs, zero crashes, hangs or
invariant violations at this commit. The DHCP bounds hole found in FZ01
remains the only parser defect the facility has surfaced.

## Verification

- PASS: fuzz target alone — 500k iterations across seven targets, exit 0,
  ~0.7 s.
- PASS: 142/142 CTest at this commit (no new CTest entries; the extended
  target replaces the FZ01 one).
- Test-only change: no kernel source modified, so the FZ01 kernel
  determinism pair and guest boot remain valid; CI re-runs the fuzz target
  under ASan+UBSan on Linux gcc (result recorded in the FINDINGS note).

## Limits

- Same as FZ01: deterministic seeded mutation, not coverage-guided; 60k
  iterations per target is a smoke budget; dispatch and stateful TCP
  connection handling are out of scope here.
