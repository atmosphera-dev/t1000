# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check a release event and render its notes. Manual runs never publish."""
import argparse
import os
from pathlib import Path
import re
import subprocess
import tomllib


class ReleaseError(Exception):
    """An invalid event or incomplete release."""


def section(changelog, version):
    """The requested version's text and its predecessor, not Unreleased."""
    headings = list(re.finditer(r"^## (\d+\.\d+\.\d+)(?: - [^\n]+)?\s*$",
                                changelog, re.MULTILINE))
    for index, heading in enumerate(headings):
        if heading[1] != version:
            continue
        end = headings[index + 1].start() if index + 1 < len(headings) else len(changelog)
        body = changelog[heading.end():end].strip()
        if not body:
            raise ReleaseError(f"CHANGELOG.md has no text for {version}")
        previous = headings[index + 1][1] if index + 1 < len(headings) else None
        return body, previous
    raise ReleaseError(f"CHANGELOG.md has no section for {version}")


def artifacts_only(event, ref):
    """A manual dispatch or a branch push can qualify files, never publish them."""
    return event == "workflow_dispatch" or (
        event == "push" and isinstance(ref, str) and ref.startswith("refs/heads/"))


def validate(event, ref, version, on_main, already_released):
    """Only a matching, unpublished tag on main can reach the publishing job."""
    if not re.fullmatch(r"\d+\.\d+\.\d+", version):
        raise ReleaseError("the workspace version must be a three-part release version")
    if artifacts_only(event, ref):
        return False
    if event != "push" or ref != f"refs/tags/v{version}":
        raise ReleaseError("the pushed tag does not match rust/Cargo.toml")
    if not on_main:
        raise ReleaseError("the tag's commit is not on main")
    if already_released:
        raise ReleaseError("a release with this tag exists already")
    return True


def notes(changelog, version, repository):
    """Like v0.1.3: changelog text, known limits, install/update instructions."""
    body, previous = section(changelog, version)
    base = f"https://github.com/{repository}"
    if "### Known limits" not in body and previous:
        body += f"\n\n### Known limits\n\nAs for [{previous}]({base}/releases/tag/v{previous})."
    return (
        body + "\n\n### Install or update\n\n"
        "On Arch Linux, take [t1000-bin](https://aur.archlinux.org/packages/t1000-bin) "
        "from the AUR. On Debian 13 and Ubuntu 24.04, download the `.deb` below and install it with "
        f"`sudo apt install ./t1000_{version}-1_amd64.deb`. "
        "For other Linux systems, unpack the archive: see "
        f"[docs/INSTALL.md]({base}/blob/v{version}/docs/INSTALL.md).\n\n"
        "If T1000 is running during the update, start it again afterwards, "
        "`systemctl --user restart t1000`, and connect your agents again, "
        "so that they see the new tools.\n")


def exists(repository, tag):
    """A 404 means absent; authentication/network errors must stop the release."""
    done = subprocess.run(["gh", "api", f"repos/{repository}/releases/tags/{tag}"],
                          text=True, capture_output=True, timeout=45)
    if done.returncode == 0:
        return True
    if "HTTP 404" in done.stderr:
        return False
    raise ReleaseError(f"cannot check the existing release: {done.stderr.strip()}")


def metadata(root, event, ref, repository, output, notes_file):
    with (root / "rust/Cargo.toml").open("rb") as stream:
        version = tomllib.load(stream)["workspace"]["package"]["version"]
    changelog = (root / "CHANGELOG.md").read_text(encoding="utf-8")
    section(changelog, version)
    sha = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=root, text=True).strip()
    on_main, released = False, False
    if event == "push" and not artifacts_only(event, ref):
        on_main = subprocess.run(
            ["git", "merge-base", "--is-ancestor", sha, "origin/main"], cwd=root,
            timeout=30).returncode == 0
        released = exists(repository, f"v{version}")
    publish = validate(event, ref, version, on_main, released)
    epoch = subprocess.check_output(
        ["git", "show", "-s", "--format=%ct", sha], cwd=root, text=True).strip()
    notes_file.write_text(notes(changelog, version, repository), encoding="utf-8")
    with output.open("a", encoding="utf-8") as stream:
        stream.write(f"version={version}\ntag=v{version}\npublish={str(publish).lower()}\n"
                     f"epoch={epoch}\n")
    print(f"{version}: {'release' if publish else 'artifacts only'}; commit {sha}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument("--event", default=os.environ.get("GITHUB_EVENT_NAME"))
    parser.add_argument("--ref", default=os.environ.get("GITHUB_REF"))
    parser.add_argument("--repository", default=os.environ.get("GITHUB_REPOSITORY"))
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--notes", type=Path, required=True)
    given = parser.parse_args()
    metadata(given.root, given.event, given.ref, given.repository, given.output, given.notes)


if __name__ == "__main__":
    main()
