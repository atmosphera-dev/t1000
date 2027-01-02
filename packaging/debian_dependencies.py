# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""dpkg dependency analysis and receipts for a browser built on another system."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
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
    command = ["dpkg-shlibdeps", "-v", "-O", f"-d{field}", f"-l{libraries}",
               *[f"-e{path}" for path in files]]
    done = subprocess.run(command, cwd=work, check=True, text=True,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          env={**os.environ, "LC_ALL": "C"}, timeout=60)
    depends = parse_result(done.stdout, field)
    providers, queries = providers_from_output(depends, done.stdout, libraries, work)
    return depends, {
        "command": [str(part) for part in command],
        "stdout": done.stdout, "stderr": done.stderr,
        "providers": providers, "provider_queries": queries,
    }


def parse_result(output, field):
    """Extract the single dependency result without discarding verbose evidence."""
    prefix = f"shlibs:{field}="
    lines = [line for line in output.splitlines() if line.startswith(prefix)]
    if len(lines) != 1:
        raise DebError(f"dpkg-shlibdeps did not produce {field}: {output}")
    return lines[0][len(prefix):]


def package_name(dependency):
    """The binary package name, before a version constraint."""
    return dependency.split()[0]


def dependency_clauses(dependencies):
    """dpkg's comma-separated requirements, each containing alternative atoms."""
    return [clause.strip() for clause in dependencies.split(",") if clause.strip()]


def clause_packages(clause):
    """Names of every provider alternative in a complete dependency clause."""
    return [package_name(atom.strip()) for atom in clause.split("|")]


def ownership_paths(path, work):
    """Query both merged-/usr spellings and the canonical library target."""
    absolute = path if path.is_absolute() else work / path
    candidates = {str(absolute), str(absolute.resolve())}
    for name in tuple(candidates):
        if name.startswith(("/lib/", "/lib64/")):
            candidates.add("/usr" + name)
        elif name.startswith(("/usr/lib/", "/usr/lib64/")):
            candidates.add(name[4:])
    return sorted(candidates)


def providers_from_output(dependencies, output, libraries, work):
    """Bind resolved system SONAMEs to installed dpkg owners in the actual result."""
    packages = {name for clause in dependency_clauses(dependencies)
                for name in clause_packages(clause)}
    resolved = {}
    for soname, name in re.findall(
            r"^dpkg-shlibdeps: debug: Library (\S+) found in (.+)$", output, re.MULTILINE):
        path = Path(name)
        absolute = path if path.is_absolute() else work / path
        if absolute.resolve().is_relative_to(libraries.resolve()):
            continue
        resolved.setdefault(soname, set()).update(ownership_paths(path, work))
    providers, queries, cache = {}, [], {}
    for soname, paths in sorted(resolved.items()):
        owners = set()
        for path in sorted(paths):
            if path not in cache:
                command = ["dpkg-query", "-S", path]
                done = subprocess.run(command, check=False, text=True, timeout=30,
                                      stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                      env={**os.environ, "LC_ALL": "C"})
                queries.append({"command": command, "stdout": done.stdout,
                                "stderr": done.stderr, "returncode": done.returncode})
                found = set()
                if done.returncode == 0:
                    for line in done.stdout.splitlines():
                        owner, separator, owned_path = line.partition(": ")
                        if separator and owned_path == path:
                            found.update(item.strip().split(":")[0]
                                         for item in owner.split(","))
                cache[path] = found & packages
            owners.update(cache[path])
        if owners:
            providers[soname] = sorted(owners)
    return providers, queries


def merge_providers(foreign, foreign_evidence, local, local_evidence):
    """Keep build-system floors; derive renamed alternatives from the same SONAME."""
    source = foreign_evidence.get("providers", {})
    target = local_evidence.get("providers", {})
    local_clauses = dependency_clauses(local)
    merged = []
    for clause in dependency_clauses(foreign):
        alternatives = [clause]
        for package in clause_packages(clause):
            sonames = [soname for soname, owners in source.items() if package in owners]
            if not sonames or any(source[soname] != [package] for soname in sonames):
                raise DebError(f"missing or ambiguous foreign provider for {package}")
            candidates = set()
            for soname in sonames:
                owners = target.get(soname, [])
                if len(owners) != 1:
                    raise DebError(f"missing or ambiguous local provider for {soname}")
                candidates.update(owners)
            if len(candidates) != 1:
                raise DebError(f"ambiguous local provider for {package}")
            provider = candidates.pop()
            matches = [item for item in local_clauses if provider in clause_packages(item)]
            if len(matches) != 1:
                raise DebError(f"unmapped local provider for {package}: {provider}")
            if provider != package and matches[0] not in alternatives:
                alternatives.append(matches[0])
        merged.append(" | ".join(alternatives))
    return ", ".join(merged)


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
            parse_result(evidence.get("stdout", ""), "Depends") != depends or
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
