# Audit A reference notes

Reviewed 10 December 2026 for published commit `a92b987`. These sources supplied engineering contracts. All code instrumentation in this audit was written against Zefite's own interfaces. The owner selected the checked-in Apache-2.0 license and NOTICE.

| Reference | Concept used | Source terms and use |
|---|---|---|
| [Linux page table documentation](https://docs.kernel.org/mm/page_tables.html) | Directory entries can terminate at different levels. Walkers must recognize the leaf level before descending. | Linux project documentation. Concept only. |
| [seL4 capabilities tutorial](https://docs.sel4.systems/Tutorials/capabilities.html) | Authority in one slot, the object it designates and the lifetime of the object are different contracts. | seL4 documentation. Concept only. |
| [MINIX 3 architecture overview](https://wiki.minix3.org/doku.php?id=developersguide:overviewofminixarchitecture) | Separate driver and service address spaces make restart and containment possible. | MINIX wiki documentation. Concept only. |
| [Microsoft x64 calling convention](https://learn.microsoft.com/en-us/cpp/build/x64-calling-convention?view=msvc-170) | Caller home space, stack alignment and nonvolatile registers constrain assembly-to-C entry and context switching. | Microsoft Learn documentation. ABI facts only. |
| [AMD64 Architecture Programmer's Manual, Vol. 2](https://docs.amd.com/v/u/en-US/24593_3.44) | Architecture reference for long-mode interrupt frames, page translation and control registers. | AMD documentation. Landing page accessible. The hardware checks in this report used QEMU register observations. |
| [RFC 9293](https://www.rfc-editor.org/rfc/rfc9293.txt) | TCP sequence space, accepted data and responsibility for retransmission. | IETF Trust terms apply to the RFC. Protocol concepts only. |
| [Linux filesystem geometry documentation](https://www.kernel.org/doc/html/latest/filesystems/ext4/super.html) | On-disk geometry and feature fields must be interpreted before traversing ext-family metadata. | Linux project documentation. Ext2 support limits still come from Zefite's implementation. |
| [UEFI boot services](https://uefi.org/specs/UEFI/2.10_A/07_Services_Boot_Services.html) | Intended reference for the memory-map key and ExitBootServices. | The site returned HTTP 403 in this environment. The stale-key finding uses Zefite's handoff code and existing firmware fixture. |

Independent decision for Phase A: observe ordinary startup with the stock binary, compare the logged root with hardware CR3, and probe read-only policy at the backing-device boundary. The findings propose design work for later owner review. External source files were not imported.
