# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""dpkg dependency analysis and receipts for a browser built on another system."""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import tempfile

RECORDER = Path("lib/t1000/lib/plugins/t1000-recorder.so")


class DebError(Exception):
    """A packaging problem, reported without a traceback."""


def elf_files(directory):
    """Only real ELF files, not resource files or duplicate symlinks."""
    result = []
    for path in sorted(directory.rglob("*")):
        if path.is_file() and not path.is_symlink():
            with path.open("rb") as stream:
                if stream.read(4) == b"\x7fELF":
                    result.append(path)
    return result


def shlibdeps(files, libraries, work, field):
    """Ask dpkg for dependencies; keep its exact command and diagnostics as evidence."""
    command = ["dpkg-shlibdeps", "-O", f"-d{field}", f"-l{libraries}",
               *[f"-e{path}" for path in files]]
    done = subprocess.run(command, cwd=work, check=True, text=True,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    prefix = f"shlibs:{field}="
    lines = [line for line in done.stdout.splitlines() if line.startswith(prefix)]
    if len(lines) != 1:
        raise DebError(f"dpkg-shlibdeps did not produce {field}: {done.stdout}")
    return lines[0][len(prefix):], {
        "command": [str(part) for part in command],
        "stdout": done.stdout, "stderr": done.stderr,
    }


def package_name(dependency):
    """The binary package name, before a version constraint."""
    return dependency.split()[0]


def control_directory(work):
    """Give dpkg enough source metadata to recognize our private libraries."""
    debian = work / "debian"
    debian.mkdir(exist_ok=True)
    (debian / "control").write_text(
        "Source: t1000\n\nPackage: t1000\nArchitecture: amd64\n", encoding="utf-8")


def fingerprints(files, base):
    """Bind a dependency receipt to the actual browser ELF files, not a version label."""
    result = {}
    for path in files:
        with path.open("rb") as stream:
            result[str(path.relative_to(base))] = hashlib.file_digest(stream, "sha256").hexdigest()
    return result


def browser_files(usr):
    return [path for path in elf_files(usr) if path != usr / RECORDER]


def read_report(path, files, base):
    """Reject a report for any other browser, including one changed after stripping."""
    report = json.loads(path.read_text(encoding="utf-8"))
    if report.get("files") != fingerprints(files, base):
        raise DebError("browser dependency receipt does not match the packaged ELF files")
    depends = report.get("dependencies")
    evidence = report.get("evidence", {})
    if (not isinstance(depends, str) or not depends or "\n" in depends or "\r" in depends or
            evidence.get("stdout") != f"shlibs:Depends={depends}\n" or
            not evidence.get("command", [None])[0] == "dpkg-shlibdeps"):
        raise DebError("invalid dpkg-shlibdeps browser dependency receipt")
    return depends, evidence


def make_report(archive, output):
    """Analyze on the browser's build system; the recorder is analyzed separately."""
    with tempfile.TemporaryDirectory(prefix="t1000-deps-") as directory:
        work = Path(directory)
        usr = work / "debian/t1000/usr"
        (usr.parent / "DEBIAN").mkdir(parents=True)
        shutil.copytree(archive / "lib", usr / "lib/t1000/lib", symlinks=True)
        (usr / "bin").mkdir()
        shutil.copy2(archive / "t1000-mcp-stdio", usr / "bin/t1000-mcp-stdio")
        control_directory(work)
        files = browser_files(usr)
        depends, evidence = shlibdeps(files, usr / "lib/t1000/lib", work, "Depends")
        report = {"files": fingerprints(files, usr), "dependencies": depends, "evidence": evidence}
    output.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("output", type=Path)
    given = parser.parse_args()
    make_report(given.archive.resolve(), given.output.resolve())


if __name__ == "__main__":
    main()
