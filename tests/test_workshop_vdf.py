"""Tests for SteamCMD workshop VDF rendering from workshop/project.xml."""

from __future__ import annotations

import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

from darkest_dungeon_patches import workshop_vdf
from darkest_dungeon_patches.paths import PATCH_ROOT


class WorkshopVdfTest(unittest.TestCase):
    def test_renders_vdf_from_repo_project_xml(self):
        with tempfile.TemporaryDirectory(prefix="dd-vdf-") as directory:
            root = Path(directory)
            content = root / "bundle"
            content.mkdir()
            staged_preview = content / "preview_icon.png"
            staged_preview.write_bytes(b"png")
            out_vdf = root / "out/workshop_item.vdf"

            meta = workshop_vdf.write_vdf(output=out_vdf, content_folder=content)
            rendered = out_vdf.read_text(encoding="utf-8")

            self.assertEqual(meta["appid"], "262060")
            self.assertEqual(meta["publishedfileid"], "3834562187")
            self.assertEqual(meta["visibility"], "0")
            self.assertEqual(meta["contentfolder"], str(content.resolve()))
            self.assertEqual(meta["previewfile"], str(staged_preview.resolve()))
            self.assertIn('"workshopitem"', rendered)
            self.assertIn('"appid" "262060"', rendered)
            self.assertIn('"publishedfileid" "3834562187"', rendered)
            self.assertIn('"title" "暗黑地牢引擎补丁 | Darkest Dungeon Patches"', rendered)
            self.assertIn('"description"', rendered)
            self.assertIn('"changenote" "v', rendered)

    def test_escapes_quotes_backslashes_and_crlf(self):
        self.assertEqual(
            workshop_vdf.escape_vdf('line1\\path "quoted"\r\nline2\rline3'),
            'line1\\\\path \\"quoted\\"\nline2\nline3',
        )

    def test_validation_rejects_invalid_inputs(self):
        with tempfile.TemporaryDirectory(prefix="dd-vdf-err-") as directory:
            root = Path(directory)
            content = root / "bundle"
            content.mkdir()
            preview = root / "preview.png"
            preview.write_bytes(b"png")

            def write_xml(
                *,
                published_id: str = "12345",
                visibility: str = "public",
                update_details: str = "v1.2.3: fix",
                preview_name: str = "preview.png",
            ) -> Path:
                xml_path = root / "project.xml"
                xml_path.write_text(
                    f"""<?xml version='1.0' encoding='utf-8'?>
<project>
  <PreviewIconFile>{preview_name}</PreviewIconFile>
  <Title>Test Title</Title>
  <UpdateDetails>{update_details}</UpdateDetails>
  <Visibility>{visibility}</Visibility>
  <ItemDescription>Line 1</ItemDescription>
  <PublishedFileId>{published_id}</PublishedFileId>
</project>
""",
                    encoding="utf-8",
                )
                return xml_path

            with self.assertRaisesRegex(ValueError, "content_folder"):
                workshop_vdf.render_from_project_xml(
                    content_folder=root / "missing",
                    project_xml=write_xml(),
                )

            for bad_id in ("abc", "１２３４５", "\u0661\u0662\u0663", "12³"):
                with (
                    self.subTest(published_id=bad_id),
                    self.assertRaisesRegex(ValueError, "PublishedFileId"),
                ):
                    workshop_vdf.render_from_project_xml(
                        content_folder=content,
                        project_xml=write_xml(published_id=bad_id),
                    )

            with self.assertRaisesRegex(ValueError, "Visibility"):
                workshop_vdf.render_from_project_xml(
                    content_folder=content,
                    project_xml=write_xml(visibility="hidden"),
                )

            with self.assertRaisesRegex(ValueError, "UpdateDetails"):
                workshop_vdf.render_from_project_xml(
                    content_folder=content,
                    project_xml=write_xml(update_details="   "),
                )

            with self.assertRaisesRegex(ValueError, "Preview image"):
                workshop_vdf.render_from_project_xml(
                    content_folder=content,
                    project_xml=write_xml(preview_name="missing.png"),
                )

    def test_cli_render_workshop_vdf(self):
        with tempfile.TemporaryDirectory(prefix="dd-vdf-cli-") as directory:
            root = Path(directory)
            content = root / "stage"
            content.mkdir()
            (content / "preview_icon.png").write_bytes(b"png")
            out_vdf = root / "item.vdf"

            proc = subprocess.run(
                [
                    sys.executable,
                    str(PATCH_ROOT / "manage.py"),
                    "render_workshop_vdf",
                    "--content-folder",
                    str(content),
                    "--output",
                    str(out_vdf),
                    "--changenote",
                    "Test note",
                ],
                capture_output=True,
                text=True,
                check=True,
            )
            payload = json.loads(proc.stdout)
            self.assertEqual(payload["output"], str(out_vdf.resolve()))
            self.assertEqual(payload["changenote"], "Test note")
            self.assertIn('"changenote" "Test note"', out_vdf.read_text(encoding="utf-8"))
