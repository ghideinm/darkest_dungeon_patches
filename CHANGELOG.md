# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [1.2.4] - 2026-12-27

### Added
- Steam Workshop VDF generator (`manage.py render_workshop_vdf`) and approval-gated `publish-steam` release job.
- Deterministic ZIP release bundles with fixed timestamps and normalized POSIX permissions.

### Changed
- Restructured player-facing `README.md`, `README.en.md`, `workshop/project.xml`, and distributed INI comments for clearer installation and troubleshooting.
- Standardized bilingual GitHub Issue templates with automatic `Type` (`Bug` / `Feature`) and default assignee.
- Cached runtime skeleton routes (keyed by live catalog signature), per-directory `.atlas` parses (`O(P + S)`), roster portrait lookup states, and catalog `game_root` lookups to eliminate stutter when opening hero panels or cycling skins (#3).

### Fixed
- Preserved modded default skin slots (`hero_A`–`hero_D`) when official-skin masking (`hide_vanilla_skins=1`) is enabled, including Windows delayed DLL loading fallback, case-insensitive directory names, official DLC baseline rig/texture fallback, and consistent highest-priority Mod ownership regardless of the masking switch (#2).

## [1.2.3] - 2026-12-13

### Added
- Root MIT `LICENSE`, bilingual `README.en.md`, `CHANGELOG.md`, `CONTRIBUTING.md`, `.editorconfig`, `.gitattributes`, and GitHub Issue/PR templates.
- Single-source-of-truth release metadata verification (`manage.py verify_release`) checking `pyproject.toml`, `package.json`, `workshop/project.xml`, `CHANGELOG.md`, and release tags, plus bundle layout regression tests.
- Split GitHub Actions `ci.yml` and `release.yml` workflows adding `clang-format`, `clang-tidy`, PR `commitlint`, cached LLVM-MinGW Windows DLL cross-compilation, Wine64 execution of Windows native fixtures, and external `SHA256SUMS.txt` on GitHub Releases.

### Changed
- Split the 2,252-line `skin_rig_patch.c` into cohesive pure-C11 modules (`native_layout.h`, `rig_route_map.h`, `skin_catalog.h`, `rig_discovery.h`, `skin_rig_linux.h`), unified the duplicated Linux/Windows `change_colour` and `start_animation` state machines, and replaced scattered magic offsets and raw OpenGL hex constants with named registries.
- Reorganized `README.md` with a unified Shields.io badge bar, clear player/developer layering, and collapsible advanced diagnostics; bundled `LICENSE` and `README.en.md` into `darkest_dungeon_patches.zip`.
- Expanded Ruff lint rules, included `tests/*.c` in `clang-format` checks, added `-DDD_RIG_RUNTIME_TEST` and high-signal `bugprone-*` checks to `clang-tidy`, and hardened `.husky` hooks to run regressions before commit.

### Fixed
- Automatically skip unusable skin entries during forward and reverse skin cycling (preserving official-skin masking and retrying once assets recover) instead of stalling on broken skins.
- Allow actors that fell back to native constructors to recover when the player explicitly switches skins after initialization, and validate preview `idle` animations before swapping shared preview sprites.

## [1.2.2] - 2026-11-11

### Added
- Rebuilt Windows `main`, `gui`, and `gui_utility` render canvases on safe render-thread frames after delayed DLL injection (verified with Darkest Dungeon DLL Mod Loader 0.2).
- Bundled Workshop cover artwork, preview icon, and `project.xml` into combined release archives, with Windows loader migration and removal instructions.

### Fixed
- Preserved native constructor fallbacks across actor hooks and adopted actors created before delayed patch loading.
- Routed town hero previews before actor sprites are loaded and preserved per-provider roster portraits when multiple mods share identical logical palette paths.

## [1.2.1] - 2026-11-08

### Fixed
- Replaced fixed 96-region Windows PE memory scanning with dynamically merged region ranges to handle copy-on-write fragmented sections.
- Grew delayed Windows resource buffers on demand before native read submission while preserving native ownership and capping reads to actual allocation size.
- Suspended peer threads during guarded Windows code edits and normalized distributed Windows INI files to CRLF.

## [1.2.0] - 2026-11-08

### Added
- Configurable memory buffers (`resource_buffer_mib` / `DD_RESOURCE_BUFFER_MIB`), dynamic cache initial capacity, and optional flushed file logging (`log_to_file` / `DD_LOG_TO_FILE`).
- Optional masking of base-game and official DLC skins for modded classes (enabled by default).
- Cross-mod action and baseline texture inheritance for custom classes.

### Changed
- Replaced the standalone Windows installer/launcher EXE with direct DLL loading (DLL Mod Loader or optional WinMM proxy) and switched Linux configuration to environment variables only.

### Fixed
- Located Windows animation entry points across optional crash-fix detours and fixed skin cycling across differing skeletons.

## [1.1.1] - 2026-11-06

### Fixed
- Preserved palette provider identities across mod sources, merged built-in overlays without duplicates, and retained official arena DLC palette entries on Windows.

## [1.1.0] - 2026-11-06

### Added
- Windows x64 WinMM proxy auto-loading (`winmm.dll` / `winmm.ini` via pinned Ultimate ASI Loader) with simplified deployment and uninstall documentation.

### Changed
- Removed legacy skin asset packaging tools to keep the repository strictly focused on engine patches.

## [1.0.0] - 2026-11-05

### Added
- Initial cross-platform release with Linux x86-64 (`LD_PRELOAD`) and experimental Windows x64 engine patches: expanded resource read buffers, native-resolution canvas, and unique-signature-based runtime skin skeleton routing.

[Unreleased]: https://github.com/ghideinm/darkest_dungeon_patches/compare/v1.2.4...HEAD
[1.2.4]: https://github.com/ghideinm/darkest_dungeon_patches/compare/v1.2.3...v1.2.4
[1.2.3]: https://github.com/ghideinm/darkest_dungeon_patches/compare/v1.2.2...v1.2.3
[1.2.2]: https://github.com/ghideinm/darkest_dungeon_patches/compare/v1.2.1...v1.2.2
[1.2.1]: https://github.com/ghideinm/darkest_dungeon_patches/compare/v1.2.0...v1.2.1
[1.2.0]: https://github.com/ghideinm/darkest_dungeon_patches/compare/v1.1.1...v1.2.0
[1.1.1]: https://github.com/ghideinm/darkest_dungeon_patches/compare/v1.1.0...v1.1.1
[1.1.0]: https://github.com/ghideinm/darkest_dungeon_patches/compare/v1.0.0...v1.1.0
[1.0.0]: https://github.com/ghideinm/darkest_dungeon_patches/releases/tag/v1.0.0
