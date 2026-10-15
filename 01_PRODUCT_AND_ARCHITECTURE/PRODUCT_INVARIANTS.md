# Product Invariants

These are binding constraints unless the project owner explicitly changes them in a versioned decision.

1. **Original kernel:** Zefite implements its own kernel. Existing kernels are research references, not a source-code base.
2. **Initial platform:** x86-64 PC, QEMU first.
3. **Isolation-first direction:** keep the privileged core small; put services in user space where practical. Moving a component into the kernel requires an ADR with evidence.
4. **Two modes, one OS:** General Purpose is default. Cybersecurity is an optional installable/removable capability pack, not a separate kernel or separate OS installation.
5. **AI is optional:** removable, provider-independent, configurable per task, and never a privileged backdoor. Local-only mode must not silently fall back to cloud.
6. **GUI-first:** ordinary tasks should have usable graphical workflows. Terminal remains available.
7. **30 GB standard install:** measure the clean standard General Purpose install using a documented reference image. Optional Cybersecurity/AI packs, models, games and user data are excluded and must be reported separately.
8. **Test progression:** VM → bootable USB → dual boot.
9. **Honest compatibility:** never promise universal driver, Windows-app, game, anti-cheat or DRM support. Maintain a test matrix and clear status labels.
10. **Evidence-led invention:** prefer mature, suitable, legally compatible technology. Invent a new component only for a documented gap and a measurable acceptance test.
11. **Security and recovery are core requirements:** diagnostics, accessibility, rollback, permissions and safe failure handling are not late polish.
12. **Prototype target:** a 12-month integrated prototype is aspirational. Safety and verification gates cannot be waived to meet a date.
