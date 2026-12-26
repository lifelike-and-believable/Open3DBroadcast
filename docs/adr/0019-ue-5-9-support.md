# 0019: Supported engine versions (UE 5.8 and 5.9)

- **Status:** Accepted (maintainer, 2026-12-26)
- **Date:** 2026-12-26
- **Amends:** [ADR 0014](0014-supported-engine-versions.md), item 1 (engines) and which engine each CI job runs on. Its policy of two engine versions at a time stands, and this ADR applies it. Win64 only stays ([ADR 0001](0001-platform-scope-first-fab-release.md)).

## Context

Epic released UE 5.9 on 2026-12-10. The plugin has built and passed its tests on UE 5.9 in PR CI
since #511 (2026-12-03), with two guarded code changes: the NVDEC decoder's colour matrix and the
separate Y, U and V planes of Electra's AV1 decoder. The nightly, the release and the descriptor did
not include it.

ADR 0014 item 2 supports two engine versions at a time, so adding UE 5.9 drops UE 5.7. UE 5.7 was the
main development engine: `ProjectSandbox.uproject` was associated with it, and the full PR CI job and
the nightly's flag-combination, Linux and Shipping game builds ran on it.

## Options considered

- **5.7, 5.8 and 5.9.** No user loses support, at the cost of one more engine for the nightly and the
  release to build in full on the one runner, and of keeping the code that only UE 5.7 needs. Rejected.
- **5.8 and 5.9.** Follows ADR 0014 item 2. Development moves to UE 5.8. Chosen.

## Decision

1. **Engines:** UE 5.8 and UE 5.9, Win64 only. UE 5.7 is no longer supported.
2. **Main development engine:** UE 5.8. `ProjectSandbox.uproject` is associated with it.
3. **PR CI:** the full UE job on UE 5.8, a reduced one on UE 5.9 (build with warnings as errors, and
   the tests).
4. **Nightly and release:** both engines in full. The nightly's flag-combination, Linux and Shipping
   game builds run on UE 5.8. A release has one plugin zip and one Fab source zip per engine.
5. **Code:** the branches that only UE 5.7 needed are removed. New guards follow ADR 0014 item 3.

## Consequences

- A project on UE 5.7 has to move to UE 5.8 or later to use the plugin. The first Fab
  release (1.0) had not shipped, so no Fab user loses support.
- An AV1 receiver no longer needs an NVIDIA GPU on any supported engine: the engine's AV1DecoderElectra plugin exists from UE 5.8, so the
  `.uplugin` no longer lists it as optional.
- Assets saved in the sandbox project with UE 5.8 no longer open in UE 5.7.
- The runner needs the released UE 5.9 installed. A preview also calls itself 5.9.0, so
  `Setup-UE.ps1` prints the engine's changelist.

## Verification / acceptance

- The nightly workflow, with its flag-combination and Shipping game builds, passes on the branch that
  makes this change.
- At the desk: AV1 receive through NVDEC on UE 5.9 with an NVIDIA GPU, which CI cannot run (its tests
  use the null RHI), and the UE 5.9 Fab zip installed into a clean project.
- A person confirms that the Fab listing form offers UE 5.9.
