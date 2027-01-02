# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Observe the installed package's AppArmor labels in a live service tree."""
import argparse
import json
from pathlib import Path
import re


PROFILES = {
    "/usr/lib/t1000/lib/t1000": "t1000-app",
    "/usr/lib/t1000/lib/alloy_guest_host": "t1000-bootstrap",
    "/usr/lib/t1000/lib/alloy_guest_engine": "t1000-engine",
}


def read_parent(entry):
    """Read host procfs ancestry, never the process's namespace-local PID."""
    status = (entry / "status").read_text()
    match = re.search(r"^PPid:\s*(\d+)$", status, re.MULTILINE)
    if match is None:
        raise ValueError(f"missing PPid: {entry}/status")
    return int(match[1])


def service_tree(service_pid, proc_root):
    """Snapshot ancestry; a vanished unrelated process is not an error."""
    parents = {}
    for entry in proc_root.iterdir():
        if not entry.name.isdecimal():
            continue
        try:
            parents[int(entry.name)] = read_parent(entry)
        except FileNotFoundError:
            continue
    if service_pid <= 0 or service_pid not in parents:
        raise ValueError(f"live service PID not found: {service_pid}")
    owned = {service_pid}
    while True:
        children = {pid for pid, parent in parents.items() if parent in owned}
        if children <= owned:
            return {pid: parents[pid] for pid in sorted(owned)}
        owned.update(children)


def collect_profiles(service_pid, proc_root=Path("/proc")):
    """Read exact installed executables only within this service's ancestry."""
    processes = []
    for pid, ppid in service_tree(service_pid, proc_root).items():
        entry = proc_root / str(pid)
        executable = str((entry / "exe").readlink())
        if executable in PROFILES:
            label = (entry / "attr/current").read_text()
            # A reparented or vanished descendant cannot provide this proof.
            if read_parent(entry) != ppid:
                raise ValueError(f"process ancestry changed: {pid}")
            processes.append({"pid": pid, "ppid": ppid, "exe": executable, "label": label})
    return processes


def validate_profiles(processes):
    """Every matching process needs its exact label, and all roles must exist."""
    errors = []
    observed = set()
    for process in processes:
        expected = PROFILES[process["exe"]]
        observed.add(expected)
        if re.fullmatch(re.escape(expected) + r"(?: \([a-z]+\))?",
                        process["label"].strip()) is None:
            errors.append(f"PID {process['pid']}: expected {expected}, got {process['label']!r}")
    errors.extend(f"missing role: {role}" for role in sorted(set(PROFILES.values()) - observed))
    return errors


def profile_report(service_pid, proc_root=Path("/proc")):
    processes = collect_profiles(service_pid, proc_root)
    errors = validate_profiles(processes)
    return {"service_pid": service_pid, "ok": not errors, "processes": processes, "errors": errors}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--service-pid", type=int, required=True)
    parser.add_argument("--output", type=Path, required=True)
    given = parser.parse_args()
    try:
        report = profile_report(given.service_pid)
    except (OSError, ValueError) as error:
        report = {"service_pid": given.service_pid, "ok": False,
                  "processes": [], "errors": [str(error)]}
    given.output.write_text(json.dumps(report, indent=2) + "\n")
    print(json.dumps(report), flush=True)
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
