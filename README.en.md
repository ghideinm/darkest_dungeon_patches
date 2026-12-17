# Darkest Dungeon Patches

[![CI](https://github.com/ghideinm/darkest_dungeon_patches/actions/workflows/ci.yml/badge.svg)](https://github.com/ghideinm/darkest_dungeon_patches/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/release/ghideinm/darkest_dungeon_patches?display_name=tag)](https://github.com/ghideinm/darkest_dungeon_patches/releases)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)
[![Platform](https://img.shields.io/badge/Platform-Windows_x64_%7C_Linux_x64-informational.svg)](#installation)
[![Bilibili](https://img.shields.io/badge/Bilibili-Creator_Space-FB7299?logo=bilibili&logoColor=white)](https://space.bilibili.com/398692528)

[简体中文](README.md) | **English**

Pure-C11 engine patches for the Steam native **Linux x86-64** and **Windows x64** builds of *Darkest Dungeon*: **configurable resource read buffers (32 MiB default)**, **native-resolution render canvases**, and **per-provider dynamic skin skeleton & portrait routing**. Never modifies game binaries on disk, never gates on game version or executable hash, and validates unique instruction signatures before writing in memory.

> **Note**: This package provides engine patches only and includes no skin assets. Install and enable your desired hero or skin mods separately.
>
> Quick jump: [Windows](#windows-x64) · [Linux](#linux-native-x86-64) · [Configuration](#configuration) · [FAQ](#faq) · [Development](#building-checking--testing)

---

## Features

- **Configurable Resource Read Buffers (32 MiB Default)**: Raises the vanilla per-file buffer cap (6 MiB on Linux, 16 MiB on Windows) up to 2047 MiB. Under delayed Windows DLL loading, existing pool buffers grow safely on demand before read submission.
- **Native-Resolution Render Canvas**: Removes the 1920×1080 render target cap while preserving 1920×1080 logical UI coordinates. On Windows delayed injection, rebuilds the `main`, `gui`, and `gui_utility` targets atomically on a safe render-thread frame boundary.
- **Per-Mod Dynamic Skeleton & Portrait Routing**:
  - Resolves skeletons and roster portraits from each skin entry's actual mod provider, preventing collisions between identically named skins across mods.
  - **Automatic Vanilla/DLC Skin Masking**: When a class has mod skins, official base/DLC palettes are skipped automatically while unmodded classes remain untouched.
  - **Cross-Mod Action Inheritance for Custom Classes**: Missing actions inherit cleanly via the game's active mod load order without duplicating shared animation files into every palette.
  - Skips broken/unusable entries during skin cycling, recovers gracefully from native constructor fallbacks, and validates preview `idle` animations.
- **Safe, Update-Resilient Injection**: All patches apply in memory only after verifying original bytes; if a future game update changes instructions, incompatible features log and skip safely (and Windows refuses/rolls back to unmodified game code).

---

## Installation

Download the latest `darkest_dungeon_patches.zip` from [GitHub Releases](https://github.com/ghideinm/darkest_dungeon_patches/releases) and extract it (verify integrity with `SHA256SUMS.txt` on the same release page), or subscribe on [Steam Workshop](https://steamcommunity.com/sharedfiles/filedetails/?id=3834562187) (**subscribing or enabling the workshop item in-game alone does not load the DLL/SO**—complete one of the setup steps below). No Python or compiler is needed to play.

### Windows (x64)

Choose **one** of the two methods below (never load the same patch twice). `dd_engine_patch.dll` enables all three features by default and reads `dd_engine_patch.ini` from the same folder. Standalone installer/launcher EXEs are no longer distributed.

#### Option 1: Darkest Dungeon DLL Mod Loader (Recommended)

1. Exit the game and install [Darkest Dungeon DLL Mod Loader](https://github.com/InuiDame/Darkest-Dungeon-DLL-Mod-Loader) (verified on v0.2).
2. Create `mods/dd_engine_patch/` inside the game root and copy `dd_engine_patch.dll` and `dd_engine_patch.ini` there (or let the loader scan `steamapps/workshop/content/262060/3834562187` directly; keep only one enabled copy).
3. Open the loader GUI, check `dd_engine_patch.dll`, save, and launch normally from Steam.

> Leave `manual_winmm.zip` zipped when using Option 1 so the loader does not scan `winmm.dll` as another mod DLL.

#### Option 2: Manual WinMM Proxy

1. Exit the game and extract `winmm.dll` and `winmm.ini` from `manual_winmm.zip`.
2. Copy all four files next to `Darkest.exe` inside `_windows/win64/` (or `_windowsnosteam/win64/` if using the non-Steam executable):
   ```text
   winmm.dll             # Third-party Ultimate ASI Loader (x64)
   winmm.ini             # Loads dd_engine_patch.dll via relative path
   dd_engine_patch.dll   # Combined engine patch (all 3 features on by default)
   dd_engine_patch.ini   # Memory, skin masking, and logging settings
   ```
3. The bundled `winmm.ini` already points to `dd_engine_patch.dll`; launch normally from Steam or `Darkest.exe`.

> The optional proxy is [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader) (MIT License, bundled as `ultimate_asi_loader_license.txt`). Do not overwrite another mod's `winmm.dll`; use Option 1 instead.

> **Upgrading / Migrating**: Exit the game, replace `dd_engine_patch.dll`, and keep your customized `dd_engine_patch.ini`. If migrating from legacy `dd_engine_patch.asi`, a manual WinMM setup, or an older custom Steam launcher, remove legacy `.asi`/`.dll`/proxy files first and restore any old Steam launch options.

---

### Linux (Native x86-64)

Use the native Linux build of *Darkest Dungeon* (disable forced Proton in Steam compatibility settings).

1. Place `libdd_resource_loading_patch.so` and `libdd_skin_rig_patch.so` in a fixed directory without spaces or colons (`:`), for example:
   ```text
   /home/<your-user>/.local/share/darkest_dungeon_patches/
   ```
2. In **Steam → Darkest Dungeon → Properties → General → Launch Options**, paste the following line (replace `user` with your actual username):
   ```text
   env DD_LOADBUFFER_PATCH=1 DD_NATIVE_RENDER=1 DD_RIG_RUNTIME=1 LD_PRELOAD=/home/user/.local/share/darkest_dungeon_patches/libdd_resource_loading_patch.so:/home/user/.local/share/darkest_dungeon_patches/libdd_skin_rig_patch.so %command%
   ```
3. Launch the game normally from Steam. Place any extra game flags after `%command%`, and merge any existing `LD_PRELOAD` libraries into the same colon-separated list.

> **Updating**: Exit the game and overwrite the two `.so` files in place.

---

## Configuration

### Windows: `dd_engine_patch.ini`

Edit `dd_engine_patch.ini` beside `dd_engine_patch.dll` (or override the path via `DD_PATCH_CONFIG`) and restart the game. Save as **UTF-8** (not UTF-16) with full-line `;` comments only:

```ini
[memory]
resource_buffer_mib=32
cache_initial_capacity=16

[skins]
hide_vanilla_skins=1

[logging]
log_to_file=0
log_file=dd_engine_patch.log
```

| Key | Default | Description |
| :--- | :--- | :--- |
| `resource_buffer_mib` | `32` | Buffer size in MiB per resource reader (`16–2047`) |
| `cache_initial_capacity` | `16` | Initial slot count for skin/class caches (grows automatically) |
| `hide_vanilla_skins` | `1` | `1`: skip base/DLC skins when mod skins exist; `0`: keep all |
| `log_to_file` | `0` | `1`: append flushed diagnostic logs to disk |
| `log_file` | `dd_engine_patch.log` | Log path relative to INI directory, or absolute UTF-8 path |

### Linux: Environment Variables

Linux reads environment variables only (`dd_engine_patch.ini` and `DD_PATCH_CONFIG` are ignored). Feature flags default to `0` unless explicitly set to `1` as in the Steam launch line above. Restart the game after edits.

| Variable | Default | Description |
| :--- | :--- | :--- |
| `DD_LOADBUFFER_PATCH` | `0` | Set `1` to enable the resource buffer patch |
| `DD_NATIVE_RENDER` | `0` | Set `1` to enable native-resolution canvas (requires `DD_LOADBUFFER_PATCH=1`) |
| `DD_RIG_RUNTIME` | `0` | Set `1` to enable dynamic mod-source skeleton/portrait routing and skin masking |
| `DD_RESOURCE_BUFFER_MIB` | `32` | Buffer size in MiB per resource reader (`6–2047`) |
| `DD_CACHE_INITIAL_CAPACITY` | `16` | Initial slot count for skin/class caches (grows automatically) |
| `DD_HIDE_VANILLA_SKINS` | `1` | `1`: skip base/DLC skins when a class has mod skins; `0`: show all |
| `DD_LOG_TO_FILE` | `0` | Set `1` to append flushed diagnostic logs to disk |
| `DD_LOG_FILE` | `dd_engine_patch.log` | Log path (relative to game working directory; parent directory must exist) |

<details>
<summary>Advanced behavior, legacy options & diagnostic events</summary>

- Invalid values fall back to defaults (duplicate INI keys retain the earlier valid value). Unavailable log paths never abort the patch or redirect game `stderr`.
- **Legacy compatibility**: `DD_PATCH_LOG` remains supported on Linux when `DD_LOG_FILE` is unset (overridden by `DD_LOG_TO_FILE=0`) and on Windows when no INI is found. On Windows, `DD_LOADBUFFER_PATCH=0` / `DD_NATIVE_RENDER=0` / `DD_RIG_RUNTIME=0` can disable individual features. `DD_RIG_MAP` is a legacy manual map entry point when `DD_RIG_RUNTIME` is off.
- **Windows canvas diagnostics**: `DD_PATCH_APPLIED` confirms instruction edits; `DD_NATIVE_CANVAS_PENDING` waits for a safe OpenGL frame; `DD_NATIVE_CANVAS_READY` (`rebuilt=1`) confirms delayed rebuild; `DD_NATIVE_CANVAS_REBUILD_FAILED` keeps original targets intact.
- **Cross-mod action inheritance for custom classes**: Skin-local skeletons and same-mod class skeletons take priority; remaining missing actions resolve via the active mod load order, and missing textures fall back to the action provider's base skin assets. Corrupt higher-priority overrides log and reject cleanly rather than silently falling back.

</details>

---

## Uninstallation & FAQ

### Uninstallation

- **Windows (Option 1)**: Exit the game and uncheck `dd_engine_patch.dll` in the DLL Mod Loader GUI (or remove `mods/dd_engine_patch/`).
- **Windows (Option 2)**: Exit the game and delete `dd_engine_patch.dll`, `dd_engine_patch.ini`, and `winmm.dll`/`winmm.ini` if not shared with other mods (if shared, remove only `dd_engine_patch.dll` from `LoadExtraPlugins`).
- **Linux**: Exit the game, remove this patch's `DD_*` variables and `.so` entries from Steam Launch Options (keeping any other `LD_PRELOAD` libraries), and delete the `.so` and log files.

### FAQ

- **Base-game or official DLC skins disappeared for some classes after installing?**
  - That is the default masking rule (`hide_vanilla_skins=1` / `DD_HIDE_VANILLA_SKINS=1`): classes with mod skins automatically hide their vanilla/DLC palettes while unmodded classes stay unchanged. Set `hide_vanilla_skins=0` in `dd_engine_patch.ini` (or `DD_HIDE_VANILLA_SKINS=0` on Linux) and restart the game to keep all palettes.
- **Will a future game update crash the patch?**
  - No. The patch matches unique instruction signatures and verifies original bytes before patching; incompatible sites log and skip safely (and Windows falls back to unmodified game code).
- **Patch is not loading on Windows?**
  - Confirm you are launching the 64-bit binary under `_windows/win64/` or `_windowsnosteam/win64/`. Merely subscribing on Steam Workshop or dropping `dd_engine_patch.dll` next to `Darkest.exe` will not load it; use Option 1 (checked and saved in the loader) or Option 2 (all 4 files present with `LoadExtraPlugins=dd_engine_patch.dll`).
- **Patch is not loading on Linux?**
  - Verify forced Proton is disabled in Steam, the `.so` directory contains no spaces or colons (`:`), and `DD_LOADBUFFER_PATCH=1` / `DD_NATIVE_RENDER=1` / `DD_RIG_RUNTIME=1` are set.
- **How should I report a bug?**
  - Enable file logging (`log_to_file=1` in INI on Windows, `DD_LOG_TO_FILE=1` on Linux) and open a [Bug Report](https://github.com/ghideinm/darkest_dungeon_patches/issues/new/choose) with your OS, patch version, loader method, reproduction steps, and log excerpt.

---

## Project Structure

```text
darkest_dungeon_patches/
├── .clang-format                 # C11 formatting rules (LLVM default style)
├── .clang-tidy                   # Clang static analysis & high-signal bugprone checks
├── .editorconfig                 # Cross-editor encoding & indentation rules
├── .gitattributes                # Cross-platform LF normalization
├── .github/                      # CI, Release workflows, and Issue/PR templates
├── .husky/                       # Git hooks (pre-commit + commit-msg)
├── CHANGELOG.md                  # Release history (Keep a Changelog)
├── CONTRIBUTING.md               # Contributor setup, testing & release guide
├── LICENSE                       # MIT License
├── licenses/                     # Third-party license texts (Ultimate ASI Loader)
├── manage.py                     # Unified dev, check, test & packaging entry point
├── pyproject.toml / uv.lock      # Canonical Python version, Ruff rules & lockfile
├── scripts/                      # Default INI templates (dd_engine_patch.ini / winmm.ini)
├── src/
│   ├── darkest_dungeon_patches/  # Offline signature validation, build, SSOT & bundling tools
│   └── native/
│       ├── common/               # Signature scan, config parser, ABI layout, routing & shared hooks
│       ├── linux/                # Linux x86-64 ELF mapping, buffer, canvas & skin hook primitives
│       └── windows/              # Windows x64 PE mapping, suspended patching, delayed canvas & pool fixes
├── tests/                        # Self-contained unit & integration tests (no game install needed)
└── workshop/                     # Steam Workshop cover artwork, preview icon & project.xml metadata
```

---

## Building, Checking & Testing

All builds, static checks, and self-contained tests run **without any local game installation**:

```bash
# Install locked Python environment and Git hooks
uv sync --locked
pnpm install

# Auto-format Python and C sources
pnpm format

# Run Ruff, clang-format, and clang-tidy (-Werror)
pnpm check

# Verify single-source-of-truth version metadata
uv run --locked manage.py verify_release

# Run self-contained regression tests
uv run --locked manage.py test

# Build combined Linux + Windows release bundle
uv run --locked manage.py bundle --windows-cc /path/to/x86_64-w64-mingw32-clang
```

See [CONTRIBUTING.md](CONTRIBUTING.md) for local Windows cross-testing (`DD_WINDOWS_CC` / `DD_WINDOWS_RUNNER`), engineering conventions, and the release process, and [CHANGELOG.md](CHANGELOG.md) for version history.

---

## License & Disclaimer

- Licensed under the [MIT License](LICENSE).
- The optional Windows manual proxy (`winmm.dll`) is [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader) under the MIT License ([licenses/ultimate_asi_loader.txt](licenses/ultimate_asi_loader.txt)).
- This project is not an official product or modification of Red Hook Studios Inc. *Darkest Dungeon* and its logos are trademarks of Red Hook Studios Inc.
