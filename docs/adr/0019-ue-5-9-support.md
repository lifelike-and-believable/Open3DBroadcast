# 0019: Supported engine versions (UE 5.7, 5.8 and 5.9)

- **Status:** Proposed. The maintainer decided on 2026-12-26 to support UE 5.9; whether UE 5.7 stays beside it awaits sign-off.
- **Date:** 2026-12-26
- **Amends:** [ADR 0014](0014-supported-engine-versions.md), items 1 (engines) and 2 (policy). Its other items stand and apply to UE 5.9 as they do to UE 5.8. Win64 only stays ([ADR 0001](0001-platform-scope-first-fab-release.md)).

## Context

Epic released UE 5.9 on 2026-12-10. The plugin has built and passed its tests on UE 5.9 in PR CI
since #511 (2026-12-03), with two guarded code changes: the NVDEC decoder's colour matrix and the
separate Y, U and V planes of Electra's AV1 decoder. The nightly, the release and the descriptor did
not include it.

ADR 0014 item 2 supports two engine versions at a time, so adding UE 5.9 would drop UE 5.7. UE 5.7 is
still the main development engine: `ProjectSandbox.uproject` is associated with it, the full PR CI job
and the nightly's flag-combination, Linux and Shipping game builds run on it, and users stay on one
engine for the length of a production (ADR 0014, "Options considered").

## Options considered

- **5.7, 5.8 and 5.9.** One more engine for the nightly and the release to build in full, on the one
  runner. No user loses support, and no code goes away. Proposed.
- **5.8 and 5.9.** Follows ADR 0014 item 2. The sandbox project, the full CI job and the nightly's
  5.7-only builds would have to move to UE 5.8 first.

## Decision

1. **Engines:** UE 5.7, UE 5.8 and UE 5.9, Win64 only. UE 5.7 stays the main development engine.
2. **Policy:** when a new minor version ships, add it in its own ADR, which also decides whether the
   oldest one is dropped. Dropping it is no longer automatic.
3. **PR CI** stays as it is: the full UE job on UE 5.7, a reduced one on UE 5.8 and on UE 5.9.
4. **Nightly and release:** UE 5.9 gets the full job, as UE 5.8 does. A release has one plugin zip and
   one Fab source zip per engine, so three of each.

## Consequences

- The nightly and the release hold the runner for one more full job each.
- The runner needs the released UE 5.9 installed. A preview also calls itself 5.9.0, so
  `Setup-UE.ps1` prints the engine's changelist.
- Desk tests that run on every engine now include UE 5.9.

## Verification / acceptance

- The nightly workflow passes on all three engines on the branch that adds UE 5.9.
- At the desk: AV1 receive through NVDEC on UE 5.9 with an NVIDIA GPU, which CI cannot run (its tests
  use the null RHI), and the UE 5.9 Fab zip installed into a clean project.
- A person confirms that the Fab listing form offers UE 5.9.
