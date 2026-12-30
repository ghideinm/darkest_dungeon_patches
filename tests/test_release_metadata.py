"""Release metadata consistency and bundle layout regressions."""

from __future__ import annotations

import hashlib
import json
import os
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest.mock import patch

from darkest_dungeon_patches import release_bundle, release_metadata


class ReleaseMetadataTest(unittest.TestCase):
    def make_repo(self, root: Path, version: str = "1.2.3", with_changelog: bool = True) -> Path:
        major, minor, _ = version.split(".")
        (root / "pyproject.toml").write_text(
            f'[project]\nname = "darkest-dungeon-patches"\nversion = "{version}"\n',
            encoding="utf-8",
        )
        (root / "package.json").write_text(
            json.dumps({"name": "darkest_dungeon_patches", "version": version}),
            encoding="utf-8",
        )
        (root / "workshop").mkdir(parents=True, exist_ok=True)
        (root / "workshop/project.xml").write_text(
            f"""<?xml version='1.0' encoding='utf-8'?>
<project>
  <UpdateDetails>v{version}：测试说明</UpdateDetails>
  <VersionMajor>{major}</VersionMajor>
  <VersionMinor>{minor}</VersionMinor>
  <ItemDescription>[url=https://github.com/ghideinm/darkest_dungeon_patches/releases/tag/v{version}]v{version}[/url]</ItemDescription>
</project>
""",
            encoding="utf-8",
        )
        if with_changelog:
            (root / "CHANGELOG.md").write_text(
                f"# Changelog\n\n## [{version}] - 2026-12-13\n\n### Fixed\n- test\n",
                encoding="utf-8",
            )
        return root

    def test_repository_metadata_is_consistent(self):
        report = release_metadata.verify()
        self.assertTrue(report["valid"], report["issues"])

    def test_detects_version_drift_across_all_sources(self):
        with tempfile.TemporaryDirectory(prefix="dd-meta-") as directory:
            root = self.make_repo(Path(directory), "1.2.3")
            valid = release_metadata.verify(root, tag="v1.2.3", require_changelog=True)
            self.assertTrue(valid["valid"], valid["issues"])

            bad_tag = release_metadata.verify(root, tag="v1.2.2", require_changelog=True)
            self.assertFalse(bad_tag["valid"])
            self.assertTrue(any("tag" in issue for issue in bad_tag["issues"]))

            (root / "package.json").write_text('{"version": "1.0.0"}', encoding="utf-8")
            bad_pkg = release_metadata.verify(root)
            self.assertFalse(bad_pkg["valid"])
            self.assertTrue(any("package.json" in issue for issue in bad_pkg["issues"]))

        with tempfile.TemporaryDirectory(prefix="dd-meta-xml-") as directory:
            root = self.make_repo(Path(directory), "1.2.3", with_changelog=False)
            xml_path = root / "workshop/project.xml"
            xml_path.write_text(
                xml_path.read_text(encoding="utf-8").replace("1.2.3", "1.2.2"),
                encoding="utf-8",
            )
            bad = release_metadata.verify(root, require_changelog=True)
            self.assertFalse(bad["valid"])
            self.assertTrue(any("UpdateDetails" in issue for issue in bad["issues"]))
            self.assertTrue(any("ItemDescription" in issue for issue in bad["issues"]))
            self.assertTrue(any("CHANGELOG.md" in issue for issue in bad["issues"]))

    def test_rejects_version_prefix_collision_in_update_details(self):
        with tempfile.TemporaryDirectory(prefix="dd-meta-prefix-") as directory:
            root = self.make_repo(Path(directory), "1.2.4")
            xml_path = root / "workshop/project.xml"
            original = xml_path.read_text(encoding="utf-8")

            for bad_details in ("v1.2.40：测试说明", "v1.2.40"):
                with self.subTest(update_details=bad_details):
                    xml_path.write_text(
                        original.replace("v1.2.4：测试说明", bad_details),
                        encoding="utf-8",
                    )
                    bad = release_metadata.verify(root, tag="v1.2.4", require_changelog=True)
                    self.assertFalse(bad["valid"])
                    self.assertTrue(any("UpdateDetails" in issue for issue in bad["issues"]))

            xml_path.write_text(
                original.replace("v1.2.4：测试说明", "v1.2.4"),
                encoding="utf-8",
            )
            exact = release_metadata.verify(root, tag="v1.2.4", require_changelog=True)
            self.assertTrue(exact["valid"], exact["issues"])


class ReleaseBundleLayoutTest(unittest.TestCase):
    def test_bundle_includes_license_checksums_and_isolated_winmm_zip(self):
        with tempfile.TemporaryDirectory(prefix="dd-bundle-layout-") as directory:
            root = Path(directory)
            output = root / "darkest_dungeon_patches"

            def fake_run(cmd, check=False):
                out_path = Path(cmd[cmd.index("-o") + 1])
                out_path.write_bytes(b"fake-elf-" + out_path.name.encode())

            def fake_windows(target: Path, compiler=None, proxy=None):
                (target / "dd_engine_patch.dll").write_bytes(b"fake-dll")
                (target / "dd_engine_patch.ini").write_bytes(b"[memory]\r\n")
                (target / "winmm.dll").write_bytes(b"fake-winmm")
                (target / "winmm.ini").write_bytes(b"[GlobalSets]\r\n")
                return {"library": str(target / "dd_engine_patch.dll")}

            with (
                patch.object(release_bundle.subprocess, "run", side_effect=fake_run),
                patch.object(release_bundle, "compile_binaries", side_effect=fake_windows),
                patch.object(release_bundle.shutil, "which", return_value="/usr/bin/clang"),
            ):
                result = release_bundle.build(output=output)

            archive = Path(result["archive"])
            self.assertTrue(archive.is_file())
            self.assertEqual(
                result["archive_sha256"], hashlib.sha256(archive.read_bytes()).hexdigest()
            )
            self.assertIn("LICENSE", result["files"])
            self.assertIn("README.md", result["files"])
            self.assertIn("README.en.md", result["files"])
            self.assertIn("SHA256SUMS", result["files"])
            self.assertIn("manual_winmm.zip", result["files"])
            self.assertIn("ultimate_asi_loader_license.txt", result["files"])
            self.assertNotIn("winmm.dll", result["files"])
            self.assertNotIn("winmm.ini", result["files"])

            with zipfile.ZipFile(archive) as zf:
                names = set(zf.namelist())
                self.assertIn("darkest_dungeon_patches/LICENSE", names)
                self.assertIn("darkest_dungeon_patches/README.en.md", names)
                self.assertIn("darkest_dungeon_patches/SHA256SUMS", names)
                self.assertIn("darkest_dungeon_patches/manual_winmm.zip", names)

            with zipfile.ZipFile(output / "manual_winmm.zip") as manual:
                self.assertEqual(set(manual.namelist()), {"winmm.dll", "winmm.ini"})

    def test_bundle_is_byte_identical_across_mtimes(self):
        def build_once(directory: Path, mtime: int) -> tuple[str, str]:
            output = directory / "darkest_dungeon_patches"

            def fake_run(cmd, check=False):
                out_path = Path(cmd[cmd.index("-o") + 1])
                out_path.write_bytes(b"fake-elf-" + out_path.name.encode())
                os.utime(out_path, (mtime, mtime))

            def fake_windows(target: Path, compiler=None, proxy=None):
                for name, data in (
                    ("dd_engine_patch.dll", b"fake-dll"),
                    ("dd_engine_patch.ini", b"[memory]\r\n"),
                    ("winmm.dll", b"fake-winmm"),
                    ("winmm.ini", b"[GlobalSets]\r\n"),
                ):
                    file_path = target / name
                    file_path.write_bytes(data)
                    os.utime(file_path, (mtime, mtime))
                return {"library": str(target / "dd_engine_patch.dll")}

            with (
                patch.object(release_bundle.subprocess, "run", side_effect=fake_run),
                patch.object(release_bundle, "compile_binaries", side_effect=fake_windows),
                patch.object(release_bundle.shutil, "which", return_value="/usr/bin/clang"),
            ):
                result = release_bundle.build(output=output)

            manual_sha = hashlib.sha256((output / "manual_winmm.zip").read_bytes()).hexdigest()
            return str(result["archive_sha256"]), manual_sha

        with (
            tempfile.TemporaryDirectory(prefix="dd-bundle-det1-") as dir1,
            tempfile.TemporaryDirectory(prefix="dd-bundle-det2-") as dir2,
        ):
            sha1, manual1 = build_once(Path(dir1), 1700000000)
            sha2, manual2 = build_once(Path(dir2), 1800000000)
            self.assertEqual(sha1, sha2)
            self.assertEqual(manual1, manual2)
