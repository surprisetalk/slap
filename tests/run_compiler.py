#!/usr/bin/env python3
"""examples/lib/qbe.slap writes what qbe takes: its self-test is a program for qbe that checks itself."""

import os, subprocess, sys, tempfile

sys.path.insert(0, os.path.dirname(__file__))
import harness

check, count = harness.make_check("compiler")


# a program's text for qbe as a file that runs
def built(ssa, to):
    for cmd in (["qbe", "-o", f"{to}.s", "-"], ["cc", "-o", to, f"{to}.s"]):
        r = subprocess.run(cmd, input=ssa, capture_output=True, text=True, timeout=60)
        check(cmd[0], r.returncode == 0, r.stderr[-2000:])
    return to


with tempfile.TemporaryDirectory() as tmp:
    with open("examples/qbe-run.slap") as f:
        r = subprocess.run(["./slap"], stdin=f, capture_output=True, text=True, timeout=60)
    check("qbe-run.slap", r.returncode == 0, r.stderr)
    r = subprocess.run([built(r.stdout, f"{tmp}/qbe-run")], capture_output=True, text=True, timeout=60)
    check("qbe-run", (r.returncode, r.stdout) == (0, "qbe-selftest-ok\n"), f"exit {r.returncode} {r.stdout!r}")
print(f"compiler: {count[0]} checks passed")
