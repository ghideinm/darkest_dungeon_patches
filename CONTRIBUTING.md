# Contributing to Darkest Dungeon Patches

Thank you for your interest in contributing! This repository maintains pure-C11 engine patches for *Darkest Dungeon* (Linux x86-64 and Windows x64) along with offline validation, build, and packaging tools.

## Prerequisites

- [uv](https://docs.astral.sh/uv/) (Python >= 3.10 environment & locked Ruff toolchain)
- [Clang](https://clang.llvm.org/) with `clang-format` and `clang-tidy`
- [pnpm](https://pnpm.io/) (for Husky Git hooks & `commitlint`)
- *(Optional, for Windows cross-builds & native Windows fixtures)*:
  - [LLVM-MinGW](https://github.com/mstorsjo/llvm-mingw) (`x86_64-w64-mingw32-clang`)
  - `wine64` (to run synthetic Windows `.exe` test fixtures on Linux)

**No commercial game files are required** for building, checking, or running the self-contained regression suite.

## Local Setup

```bash
uv sync --locked
pnpm install
```

## Development Workflow

All Python and test entry points go through `manage.py` using `uv run --locked`; formatting and native lint checks are wired via `package.json`:

```bash
# Auto-format Python (Ruff) and C (clang-format LLVM style)
pnpm format

# Run full lint, format, and clang-tidy suite (0 warnings allowed)
pnpm check

# Verify version & release metadata consistency across pyproject.toml / package.json / workshop/project.xml
uv run --locked manage.py verify_release

# Run self-contained regression tests
uv run --locked manage.py test
```

### Running Optional Windows Native Fixtures Locally

When `DD_WINDOWS_CC` and `DD_WINDOWS_RUNNER` are unset, the Windows native fixture tests are skipped locally (they run automatically in GitHub Actions `windows-cross-check`). To run all tests locally on Linux:

```bash
DD_WINDOWS_CC=/path/to/x86_64-w64-mingw32-clang \
DD_WINDOWS_RUNNER=wine64 \
  uv run --locked manage.py test
```

You can also pass `DD_WINDOWS_PROXY=/path/to/winmm.dll` to exercise the WinMM proxy path in `test_windows_port.py`.

### Read-Only Compatibility Checks Against a Local Game Copy

```bash
# Inspect Linux binary compatibility and compile local .so files into system temp
uv run --locked manage.py check --game-root /path/to/DarkestDungeon

# Inspect Windows binary compatibility (read-only; never launches the game)
uv run --locked manage.py windows_check --game-root /path/to/DarkestDungeon
```

## Engineering Conventions

- **Scope discipline**: Keep this repository strictly focused on engine patches and their build/check/test tooling. Never commit commercial game files, saves, skin assets, build outputs, or temporary logs.
- **Naming**: Use `snake_case` for directories, source files, scripts, and configs.
- **C11 safety**: Compile with `-std=c11 -Wall -Wextra -Werror` and LLVM `clang-format` defaults. Never gate patch loading on game version or full executable hashes; always resolve via unique instruction signatures and verify original instructions before patching.
- **Commit messages**: Follow [Conventional Commits](https://www.conventionalcommits.org/) enforced by Husky + `commitlint`. Do not bypass hooks with `--no-verify`.

## Releasing a New Version

1. Update the canonical version in `pyproject.toml` (`[project].version`), run `uv lock`, and align:
   - `package.json` (`"version"`)
   - `workshop/project.xml` (`VersionMajor`, `VersionMinor`, `UpdateDetails`, release tag URL)
   - `CHANGELOG.md` (add `## [X.Y.Z] - YYYY-MM-DD`)
2. Verify everything locally:
   ```bash
   pnpm check
   uv run --locked manage.py verify_release --tag vX.Y.Z --require-changelog
   uv run --locked manage.py test
   ```
3. Merge to `main`, create an annotated tag `vX.Y.Z`, and push. GitHub Actions `.github/workflows/release.yml` automatically validates tag/metadata parity, builds the combined Linux + Windows archive, generates `SHA256SUMS.txt`, and publishes the GitHub Release.
4. After the GitHub Release is published, the `publish-steam` job pauses at the `steam-workshop` GitHub Environment gate for manual reviewer confirmation. Once approved, it generates a temporary VDF via `uv run --locked manage.py render_workshop_vdf` and uploads the staged bundle using `STEAM_USERNAME` and `STEAM_CONFIG_VDF` configured in that environment.

You can preview the generated VDF locally against any unpacked bundle directory:

```bash
uv run --locked manage.py render_workshop_vdf \
  --content-folder /tmp/dd-bundle/darkest_dungeon_patches \
  --output /tmp/workshop_item.vdf
```

### Refreshing Expired SteamCMD Credentials

If `STEAM_CONFIG_VDF` expires (e.g., password change or token revocation), refresh it in an isolated `HOME` so your desktop Steam client config stays untouched:

```bash
mkdir -p /tmp/steamcmd_home
HOME=/tmp/steamcmd_home steamcmd +login <steam_username> +quit
HOME=/tmp/steamcmd_home steamcmd +login <steam_username> +quit   # verify passwordless login
CFG="$(find /tmp/steamcmd_home -name config.vdf | head -n 1)"
base64 -w0 "$CFG" | gh secret set STEAM_CONFIG_VDF --env steam-workshop
rm -rf /tmp/steamcmd_home
```
