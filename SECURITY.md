# Security Policy

## Supported Releases
Weft OS and the Zefite kernel are currently in active development. Only the latest commit on `main` and active phase branches are actively evaluated for security issues.

## Reporting a Vulnerability
If you discover a security vulnerability, please report it privately:
1. Contact the project owner directly or open a private GitHub Security Advisory.
2. Provide a clear description, reproduction steps, potential impact, and any proof-of-concept logs.
3. Do not disclose vulnerabilities publicly until an analysis and fix have been coordinated.

## Architectural Security Principles
- **Small Privileged Core**: Minimal privileged kernel space to reduce attack surface.
- **Strict User Space Boundaries**: Services communicate through validated, capability-checked IPC.
- **No Privileged AI Backdoors**: AI agents have zero direct hardware/kernel access; all requests route through permission-gated user-space broker APIs.
- **No Silent Cloud Fallback**: When in local-only mode, network requests fail explicitly rather than quietly transmitting data to third parties.
