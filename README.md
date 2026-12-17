# Spectrae

Real-time, audio-reactive music visualizer targeting Linux, Windows, Android, and Fire TV. Built in C++20 with SDL3 and an isolated `libprojectM` v4 adapter for MilkDrop `.milk` preset compatibility.

The previous Flutter prototype lives on the `legacy` branch.

## Documentation

- [Design document](docs/design.md): architecture, platform scope, verification pyramid, and milestones.
- [Releasing](docs/releasing.md): tagged releases, signing secrets, and package contents.
- [Architecture Decision Records](docs/adr/):
  - [ADR-0001](docs/adr/0001-cpp20-sdl3-native-host.md): C++20 core with SDL3 native host
  - [ADR-0002](docs/adr/0002-projectm-isolation-and-milkdrop-strategy.md): `libprojectM` v4 isolation and MilkDrop strategy
  - [ADR-0003](docs/adr/0003-audio-capture-and-platform-fallbacks.md): cross-platform audio capture and fallback policy
  - [ADR-0004](docs/adr/0004-autonomous-ai-verification-and-tooling.md): autonomous AI verification pyramid and tooling
  - [ADR-0005](docs/adr/0005-agpl-3-only-license.md): AGPL-3.0-only license
- [Agent guidelines](AGENTS.md): coding standards, checks, skills, and workflow rules.

## Quick start

```bash
./x doctor      # Verify local toolchains and print fixes for missing tools
./x setup       # Install the git hook that speeds up new worktrees (once per clone)
./x lint-deps   # Check module include and CMake dependency boundaries
./x check       # Run the local PR verification gate
```

## License

Copyright (C) 2026 Davide Bertoni. Spectrae is licensed under the [GNU Affero General Public License v3.0 only](LICENSE) (`AGPL-3.0-only`).

Third-party code, fonts, MilkDrop presets, and textures keep their own terms; see [`NOTICE.txt`](hosts/android/app/src/main/assets/licenses/NOTICE.txt).
