"""Single-source-of-truth version and release metadata verification."""

from __future__ import annotations

import json
import re
import xml.etree.ElementTree as ET
from pathlib import Path

from .paths import PATCH_ROOT

SEMVER_PATTERN = re.compile(r"^(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)$")


def read_project_version(root: Path = PATCH_ROOT) -> str:
    """Read canonical project version from pyproject.toml [project].version."""
    text = (root / "pyproject.toml").read_text(encoding="utf-8")
    try:
        import tomllib
    except ModuleNotFoundError:
        in_project = False
        for line in text.splitlines():
            stripped = line.strip()
            if stripped.startswith("[") and stripped.endswith("]"):
                in_project = stripped == "[project]"
                continue
            if in_project:
                match = re.match(r'^version\s*=\s*"([^"]+)"', stripped)
                if match:
                    return match.group(1)
        raise ValueError("pyproject.toml is missing [project].version") from None
    data = tomllib.loads(text)
    version = data.get("project", {}).get("version")
    if not isinstance(version, str) or not version:
        raise ValueError("pyproject.toml is missing [project].version")
    return version


def verify(
    root: Path = PATCH_ROOT,
    tag: str | None = None,
    require_changelog: bool = False,
) -> dict[str, object]:
    """Validate version consistency across repository metadata files."""
    version = read_project_version(root)
    match = SEMVER_PATTERN.match(version)
    if not match:
        raise ValueError(f"pyproject.toml version must be MAJOR.MINOR.PATCH, got: {version!r}")
    major, minor, patch = (int(part) for part in match.groups())
    issues: list[str] = []

    if tag is not None and tag != f"v{version}":
        issues.append(f"tag {tag!r} does not match pyproject.toml version 'v{version}'")

    package_data = json.loads((root / "package.json").read_text(encoding="utf-8"))
    package_version = package_data.get("version")
    if package_version != version:
        issues.append(
            f"package.json version {package_version!r} does not match pyproject.toml {version!r}"
        )

    workshop_xml = root / "workshop/project.xml"
    tree = ET.parse(workshop_xml)
    project = tree.getroot()
    xml_major = (project.findtext("VersionMajor") or "").strip()
    xml_minor = (project.findtext("VersionMinor") or "").strip()
    if xml_major != str(major) or xml_minor != str(minor):
        issues.append(
            f"workshop/project.xml VersionMajor/Minor ({xml_major}.{xml_minor}) "
            f"does not match {major}.{minor}"
        )

    update_details = (project.findtext("UpdateDetails") or "").strip()
    if not re.match(rf"^v{re.escape(version)}(?:[^0-9]|$)", update_details):
        issues.append(f"workshop/project.xml UpdateDetails should start with 'v{version}'")

    description = project.findtext("ItemDescription") or ""
    expected_tag_url = f"releases/tag/v{version}"
    if expected_tag_url not in description:
        issues.append(
            f"workshop/project.xml ItemDescription does not reference {expected_tag_url!r}"
        )

    changelog = root / "CHANGELOG.md"
    changelog_checked = False
    if changelog.exists():
        changelog_checked = True
        heading_pattern = re.compile(rf"^## \[{re.escape(version)}\](?:\s|$)", re.M)
        if not heading_pattern.search(changelog.read_text(encoding="utf-8")):
            issues.append(f"CHANGELOG.md is missing section '## [{version}]'")
    elif require_changelog:
        issues.append("CHANGELOG.md is missing")

    return {
        "valid": not issues,
        "version": version,
        "major": major,
        "minor": minor,
        "patch": patch,
        "tag": tag,
        "changelog_checked": changelog_checked,
        "issues": issues,
    }
