# Ledger reconciliation — FINDINGS.md statuses aligned with completed remediations

14 December 2026. Baseline `d3ff038` on `phase/e04-nt03-nt04-net-expiry`. This micro-phase performs no code change. Twenty-one finding entries in [FINDINGS.md](../../audit/FINDINGS.md) described fixes that were committed, tested and reported, but whose status lines still read OPEN. The ledger now reflects the repository.

## Method

For each finding, an independent verification pass (five parallel reviewers, read-only) checked three things against the current tree:

1. The fix commit is an ancestor of HEAD and the concrete artifacts named in the remediation report (functions, constants, flags, gates) exist in the current source at the cited locations.
2. The remediation report's verification table documents PASS evidence, and any test it names exists in the named test file.
3. The regression evidence is specific to the finding's own regression check.

An entry was flipped to `Status: RESOLVED on the development branch.` only when all three held; each entry gained a `Fix:` line naming the actual artifacts and a `Result and limits:` line citing the evidence and any residual limitation.

## Reconciled findings (21)

| Finding | Fix commit(s) | Report | Residual recorded |
|---|---|---|---|
| VM01 | `e01e28e`, `ac3808f` | B02_VMM_ACTIVATION | none |
| VM02 | `e01e28e`, `ac3808f` | B02_VMM_ACTIVATION | translation through pre-existing 2 MiB/1 GiB leaves is source-verified only |
| VM03 | `e01e28e` era + B01 criterion | B01 (+B02 scope closure) | none |
| VM04 | `e01e28e`, `ac3808f` | B02_VMM_ACTIVATION | none |
| VM05 | `a87edf2`, `ac3808f` | B02_VMM_ACTIVATION | none |
| VM06 | `a87edf2`, `ac3808f` | B02_VMM_ACTIVATION | none |
| VM07 | `e01e28e`, `ac3808f` | B02_VMM_ACTIVATION | none |
| PM01 | `0cc339a` | B02_VMM_ACTIVATION | `PMM_FREE_ERR_RESERVED` asserted only indirectly |
| PM03 | `0cc339a` | B02_VMM_ACTIVATION | measured bitmap-bytes / worst interrupt-disabled-time study not produced |
| HP01 | `4392ca1`, `ac3808f` | B02_VMM_ACTIVATION | none |
| HP02 | `4392ca1`, `ac3808f` | B02_VMM_ACTIVATION | none |
| BT01 | `e01e28e`, `ac3808f` | B01, B02_VMM_ACTIVATION | none (fixture re-reproduced 14 Dec session) |
| BT02 | `bf8eb40` | C01 | none (probe PASS `if_enabled=true, halted=1`) |
| SC01 | `bf8eb40` | C01 | per-CPU scheduler state for SMP tracked under SC04 |
| SC02 | `bf8eb40` | C01 | none |
| SC03 | `bf8eb40` | C01 | guard pages and Ring 3 extended-state saving deferred (VM08 / Ring 3 bring-up) |
| UA01 | `4bc10ee` | UA01 | none (bare-metal Ring 3 #PF probe `handled_faults=3/unhandled=0`) |
| FS01 | pre-`690a852` follow-up lineage | FS01 | report's `Paging and interrupt progress FAIL` row described the pre-activation boot state, closed by VM01/BT02 |
| FS05 | `1ef8c9f` | FS05 | none |
| FS06 | `a1cda3e` | FS06 | none |
| SV01 | `a78c810` | SV01 | none |

FS01 was reconciled separately from the batch: its entry carried a stale `FAIL` result line next to a follow-up paragraph documenting the resolved defect; the filesystem-specific verification rows in its report are all PASS, and the fix artifacts (`ext2_read_only`, `-EROFS` metadata gating, `active_marker_pending` dirty-state retention) were confirmed in HEAD before the flip.

## Census after reconciliation

- 38 entries `Status: RESOLVED on the development branch.` or closed.
- 11 entries OPEN, all architectural gaps or unstarted defects: AR01, TE01, VM08, PM04, HP03, SC04, IR04, AR02, BL01, BL02, IR05. None has a fix commit or remediation report.

## Open observations (not findings)

- The live boot direct map covers 158 of 166 MiB of usable RAM (`[VMM] Direct map` serial line, 14 Dec session). Identifying which usable region lies outside the direct map is an open observation for the next memory-related micro-phase; it does not affect the CR3 or RO-policy acceptance evidence.

## Reproduction

```bash
git log --oneline --grep="audit\|fix" | head -30   # fix commits per finding
grep -n "Status:" audit/FINDINGS.md | sort | uniq -c -f2 | sort -rn | head
```

Host suite at reconciliation time: 139/139 CTest targets, build warning-free (December 14 session). No code changed in this micro-phase; the suite result carries over from the same tree.
