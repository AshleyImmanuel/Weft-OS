# TCP receive-window accounting

Reviewed 11 December 2026. RFC 9293 section 3.10.7 covers the relationship between accepted sequence space, buffered data and FIN. Section 3.8.6.1 describes receiver acknowledgments while the window is closed. RFC 9293 is an IETF standard published under the IETF Trust terms and BCP 78. [RFC 9293](https://www.rfc-editor.org/rfc/rfc9293.html)

Weft's receiver uses its existing fixed-size ring as the storage limit. It accepts contiguous bytes, skips an overlap already acknowledged, and requests missing data by repeating the current cumulative ACK. Draining a full ring triggers a window update. A FIN can advance the receive sequence only at its own in-window position. This design uses the protocol specification and Weft's existing socket layout. [Receive contract](../adr/ADR-0035-TCP-PROTOCOL-ENGINE-AND-STATE-MACHINE.md)
