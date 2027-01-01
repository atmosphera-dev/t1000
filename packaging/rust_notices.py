# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""The license texts of the Rust packages that go into T1000's programs."""
import json
from pathlib import Path
import subprocess

PROGRAMS = ("t1000-mcp", "t1000-mcp-stdio")
TARGET = "x86_64-unknown-linux-gnu"
NAMES = ("LICENSE", "LICENCE", "COPYING", "NOTICE", "COPYRIGHT", "UNLICENSE")


def read_metadata(workspace):
    """What Cargo knows of all packages."""
    return json.loads(subprocess.run(
        ["cargo", "metadata", "--locked", "--format-version=1",
         f"--filter-platform={TARGET}"],
        cwd=workspace, check=True, stdout=subprocess.PIPE).stdout)


def shipped_packages(metadata, programs=PROGRAMS):
    """The packages of others that are in the programs, not those that only build or test them."""
    packages = {package["id"]: package for package in metadata["packages"]}
    nodes = {node["id"]: node for node in metadata["resolve"]["nodes"]}
    waiting = [name for name, package in packages.items() if package["name"] in programs]
    seen = set()
    while waiting:
        package = waiting.pop()
        if package not in seen:
            seen.add(package)
            waiting += [needed["pkg"] for needed in nodes[package]["deps"]
                        if any(kind["kind"] is None for kind in needed["dep_kinds"])]
    # Those without a source are T1000's own.
    return sorted((packages[name] for name in seen if packages[name]["source"]),
                  key=lambda package: (package["name"], package["version"]))


def notice(package):
    """The heading and all license files of one package."""
    title = f"{package['name']} {package['version']}  {package['license']}"
    if package.get("repository"):
        title += f"  {package['repository']}"
    line = "=" * 78
    files = sorted(file for file in Path(package["manifest_path"]).parent.iterdir()
                   if file.is_file() and file.name.upper().startswith(NAMES))
    texts = [f"--- {file.name}\n{file.read_text(errors='replace')}" for file in files]
    return "\n".join([line, title, line,
                      *(texts or ["(The package has no license file of its own.)"])])


def notices(metadata):
    return "\n".join(notice(package) for package in shipped_packages(metadata)) + "\n"
