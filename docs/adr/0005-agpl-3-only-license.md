# ADR-0005: License Spectrae under AGPL-3.0-only

- **Status:** Accepted
- **Date:** 2026-12-16

## Context

The repository is public but had no license, so others had no defined right to use, change, or redistribute it. The project should stay open source while keeping as much control as possible with its author, including the option to sell commercial licenses later.

## Decision

1. **Spectrae's own code is licensed under `AGPL-3.0-only`.** Anyone who distributes a modified version, or lets users interact with one over a network, must offer its source under the same license. It is the strongest widely used copyleft license approved by the OSI.
2. **`only`, not `or-later`.** Moving to a future AGPL version stays the author's choice.
3. **One root [`LICENSE`](../../LICENSE) file covers all first-party code.** It holds the verbatim license text. Source files carry no per-file license headers, which are optional and would add noise to every file.
4. **Third-party material keeps its own terms.** This covers `third_party/` (`libprojectM` is LGPL-2.1, and so is our patch to it), the Gradle wrapper (Apache-2.0), and the community MilkDrop presets and textures ([ADR-0007](0007-community-presets-without-confirmed-license.md)).

Rejected: MIT and Apache-2.0 allow closed-source forks, GPL-3.0 does not cover network-hosted versions, and source-available licenses such as PolyForm Noncommercial are not open source.

## Consequences

- Closed-source products cannot embed Spectrae's code without a separate license from the author.
- Selling such licenses requires the rights to all of the code. Before merging an outside contribution, agree on a contributor license agreement that allows relicensing.
- Copies already received under the AGPL keep those terms, even if later versions change license.
- New dependencies must be compatible with AGPL-3.0. The current ones are: LGPL-2.1 `libprojectM`, zlib SDL3, public domain or MIT-0 `miniaudio`, BSD-3-Clause and MIT GLEW (inside the Windows `projectM-4.dll`), and BSL-1.0 Catch2 (tests only).
- The APK ships the AGPL text and third-party notices in `assets/licenses/`; the Windows build puts them in `licenses/` beside `spectrae_desktop.exe`.
- The license does not cover the Spectrae name as a trademark.
