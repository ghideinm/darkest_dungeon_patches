"""Render SteamCMD workshop_build_item VDF files from workshop/project.xml."""

from __future__ import annotations

import xml.etree.ElementTree as ET
from pathlib import Path

from .paths import PATCH_ROOT

DARKEST_DUNGEON_APP_ID = "262060"
VISIBILITY_MAP = {
    "public": "0",
    "friendsonly": "1",
    "private": "2",
    "unlisted": "3",
}


def escape_vdf(value: str) -> str:
    """Escape backslashes and double quotes for Valve KeyValues strings."""
    normalized = value.replace("\r\n", "\n").replace("\r", "\n")
    return normalized.replace("\\", "\\\\").replace('"', '\\"')


def render_from_project_xml(
    content_folder: Path,
    project_xml: Path = PATCH_ROOT / "workshop/project.xml",
    preview_file: Path | None = None,
    changenote: str | None = None,
    app_id: str = DARKEST_DUNGEON_APP_ID,
) -> tuple[str, dict[str, str]]:
    """Build a SteamCMD workshopitem VDF payload and metadata summary."""
    content_dir = Path(content_folder).expanduser().resolve()
    if not content_dir.is_dir():
        raise ValueError(f"content_folder does not exist or is not a directory: {content_folder}")

    xml_path = Path(project_xml).expanduser().resolve()
    root = ET.parse(xml_path).getroot()

    published_id = (root.findtext("PublishedFileId") or "").strip()
    if not published_id or not (published_id.isascii() and published_id.isdigit()):
        raise ValueError(
            f"workshop/project.xml PublishedFileId must be ASCII digits, got: {published_id!r}"
        )

    title = (root.findtext("Title") or "").strip()
    if not title:
        raise ValueError("workshop/project.xml Title is missing")

    resolved_changenote = (
        changenote.strip()
        if changenote is not None
        else (root.findtext("UpdateDetails") or "").strip()
    )
    if not resolved_changenote:
        raise ValueError("changenote / workshop/project.xml UpdateDetails must not be empty")

    visibility_name = (root.findtext("Visibility") or "public").strip().lower()
    if visibility_name not in VISIBILITY_MAP:
        raise ValueError(f"Unsupported workshop Visibility: {visibility_name!r}")
    visibility = VISIBILITY_MAP[visibility_name]

    if preview_file is not None:
        resolved_preview = Path(preview_file).expanduser().resolve()
    else:
        icon_name = (root.findtext("PreviewIconFile") or "").strip()
        if not icon_name:
            raise ValueError("workshop/project.xml PreviewIconFile is missing")
        candidate = content_dir / icon_name
        resolved_preview = (
            candidate if candidate.is_file() else xml_path.parent / icon_name
        ).resolve()

    if not resolved_preview.is_file():
        raise ValueError(f"Preview image does not exist: {resolved_preview}")

    description = (root.findtext("ItemDescription") or "").strip()
    fields = (
        ("appid", app_id),
        ("publishedfileid", published_id),
        ("contentfolder", str(content_dir)),
        ("previewfile", str(resolved_preview)),
        ("visibility", visibility),
        ("title", title),
        ("description", description),
        ("changenote", resolved_changenote),
    )
    lines = ['"workshopitem"', "{"]
    for key, value in fields:
        lines.append(f'    "{key}" "{escape_vdf(value)}"')
    lines.append("}")
    metadata = dict(fields)
    return "\n".join(lines) + "\n", metadata


def write_vdf(
    output: Path,
    content_folder: Path,
    project_xml: Path = PATCH_ROOT / "workshop/project.xml",
    preview_file: Path | None = None,
    changenote: str | None = None,
    app_id: str = DARKEST_DUNGEON_APP_ID,
) -> dict[str, str]:
    """Render and write a SteamCMD workshopitem VDF file."""
    vdf_text, metadata = render_from_project_xml(
        content_folder=content_folder,
        project_xml=project_xml,
        preview_file=preview_file,
        changenote=changenote,
        app_id=app_id,
    )
    out_path = Path(output).expanduser().resolve()
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(vdf_text, encoding="utf-8", newline="\n")
    return {"output": str(out_path), **metadata}
