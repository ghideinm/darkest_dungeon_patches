"""Build a flat Linux x64 / Windows x64 release without any game resources."""

from __future__ import annotations

import hashlib
import platform
import shutil
import subprocess
import tempfile
import zipfile
from pathlib import Path

from .paths import COMMON_NATIVE, LINUX_NATIVE, PATCH_ROOT
from .windows_port import compile_binaries

HERE = PATCH_ROOT
FIXED_ZIP_TIME = (2026, 1, 1, 0, 0, 0)


def _write_deterministic_zip(archive_path: Path, entries: list[tuple[Path, str]]) -> None:
    """Write zip entries with fixed timestamps and POSIX permissions."""
    with zipfile.ZipFile(archive_path, "w", zipfile.ZIP_DEFLATED) as bundle:
        for path, arcname in entries:
            info = zipfile.ZipInfo(arcname, date_time=FIXED_ZIP_TIME)
            info.compress_type = zipfile.ZIP_DEFLATED
            mode = 0o755 if path.suffix == ".so" else 0o644
            info.external_attr = mode << 16
            bundle.writestr(info, path.read_bytes())


def build(
    output: Path | None = None, windows_cc: str | None = None, windows_proxy: Path | None = None
):
    if platform.system() != "Linux" or platform.machine().lower() not in ("x86_64", "amd64"):
        raise RuntimeError("Combined release build requires a Linux x86-64 host")
    root = Path(output) if output else Path(tempfile.mkdtemp(prefix="dd-release-"))
    if root.exists() and any(root.iterdir()):
        raise ValueError("Release output must be an empty directory")
    archive = root.parent / (root.name + ".zip")
    if archive.exists():
        raise ValueError("Release archive already exists; choose a new output directory")
    root.mkdir(parents=True, exist_ok=True)
    compiler = shutil.which("clang")
    if not compiler:
        raise RuntimeError("Release build requires Linux x64 Clang")
    common = [compiler, "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror"]
    for source, name in (
        (LINUX_NATIVE / "resource_loading_patch.c", "libdd_resource_loading_patch.so"),
        (COMMON_NATIVE / "skin_rig_patch.c", "libdd_skin_rig_patch.so"),
    ):
        subprocess.run(
            [*common, "-fPIC", "-shared", str(source), "-ldl", "-lm", "-o", str(root / name)],
            check=True,
        )
    windows = compile_binaries(root, windows_cc, windows_proxy)
    for name in ("README.md", "README.en.md", "LICENSE"):
        shutil.copyfile(HERE / name, root / name)
    for name in ("cover.png", "preview_icon.png", "project.xml"):
        shutil.copyfile(HERE / "workshop" / name, root / name)
    shutil.copyfile(
        HERE / "licenses/ultimate_asi_loader.txt", root / "ultimate_asi_loader_license.txt"
    )
    # DLL Mod Loader recursively scans Mod directories. Keep the optional WinMM
    # proxy inside an archive so it cannot be mistaken for another Mod DLL.
    _write_deterministic_zip(
        root / "manual_winmm.zip",
        [(root / name, name) for name in ("winmm.dll", "winmm.ini")],
    )
    for name in ("winmm.dll", "winmm.ini"):
        (root / name).unlink()
    files = sorted(path for path in root.iterdir() if path.is_file())
    (root / "SHA256SUMS").write_text(
        "".join(
            hashlib.sha256(path.read_bytes()).hexdigest() + "  " + path.name + "\n"
            for path in files
        ),
        encoding="utf-8",
    )
    archive_root = root.name if output else "darkest_dungeon_patches"
    _write_deterministic_zip(
        archive,
        [(path, archive_root + "/" + path.name) for path in sorted(root.iterdir())],
    )
    return {
        "directory": str(root),
        "archive": str(archive),
        "archive_sha256": hashlib.sha256(archive.read_bytes()).hexdigest(),
        "files": [path.name for path in sorted(root.iterdir())],
        "windows_library": windows["library"],
        "game_files_required": False,
        "runtime_verified": False,
    }
