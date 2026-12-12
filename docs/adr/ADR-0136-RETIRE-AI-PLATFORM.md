# ADR-0136 Retire the optional AI platform

Accepted by the project owner on 12 December 2026. This decision supersedes ADR-0067 and ADR-0085 through ADR-0096.

Weft OS ships a General Purpose desktop and signed application, mode and driver packages. The platform broker, local and cloud adapters, model selection, scoped AI actions and AI settings have been retired. The existing package sandbox and signature checks continue to govern optional software.

Package class numbers are part of signed metadata. Classes 0, 1, 2 and 4 keep their meanings. Class 3 and permission bit 7 remain reserved. Installing a legacy AI manifest or validating a repository index that contains class 3 returns an error. A publisher updating such an index must remove retired entries and sign the revised index. Existing driver packages keep their original class and signature input. This change performs no disk migration or deletion of user data.

Stage I reports and the AI threat model describe historical releases. The previous implementation is available at `f7c4dc2`.
