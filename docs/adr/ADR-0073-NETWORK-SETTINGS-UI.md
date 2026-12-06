# ADR-0073: Network Settings UI and Live Interface Validation

- Status: Accepted (Stage H / Phase U03)
- Date: 2026-11-25
- Deciders: Zefite OS Architecture

## Context
General Purpose desktop users require GUI network configuration (interface inspection, connect/disconnect link toggle, static IPv4 configuration) wired directly to live `DEV_CLASS_NET` devices rather than disconnected UI stubs.

## Decision
Define `gp_net_ui.h` / `gp_net_ui.c` (`gp_net_ui_t`):
1. Queries real registered network devices via `devmgr_find_by_class(DEV_CLASS_NET, ...)` and `device_lookup_by_name`.
2. Enforces `IDENTITY_RIGHT_NET_ADMIN` authorization before mutating interface link or address configuration.
3. Validates IPv4 strings strictly, rejecting zero/broadcast host addresses and non-contiguous netmasks with `-EINVAL` and actionable status text.
4. Reflects actual link flags (`NET_FLAG_UP`), MAC formatting, IPv4 parameters, and TX/RX packet statistics.

## Consequences
- Every GUI network state indicator matches kernel `net_device_t` state and fails loudly on malformed configs or missing adapters.
