#!/usr/bin/env python3
"""examples/compiler.slap against slap itself: a compiled program must print, fail and exit as ./slap does. It goes over each example that needs no argument, the
programs of run_slap.py, and random ones. The compiler compiles itself first, and both it and what it makes of itself must write the same text.

python3 tests/compiler-refs.py [programs of each kind] [seed]"""

import glob, os, re, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor

os.chdir(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, "tests")
import harness

# what only slap has: limits that follow from its memory, and a build without a window
ONLY_SLAP = re.compile(r"words of the stack|needs a window|more than (256 fields|64 |100 deep)|longer than 16 MiB|this is nested too deep|nested more than|too long to compile")
OWN = "examples/compiler.slap"


def run(cmd, **k):
    return subprocess.run(cmd, capture_output=True, stdin=subprocess.DEVNULL, timeout=60, **k)


def differs(compiler, path, to):
    """What a program does in another way once it is compiled. Else "same", "refused", or "skipped" for one that meets a limit of slap's own."""
    shown = lambda r: f"{r.returncode} {(r.stdout + r.stderr)[-300:]!r}"
    want = run(["./slap", *(["--headless"] if path.startswith("examples/") else []), "--run", path])
    if ONLY_SLAP.search(want.stderr.decode(errors="replace")):
        return "skipped"
    made = run([*compiler, path])
    if made.returncode:
        # tests/checker-refs.py looks at the words in which a program is refused
        refused = run(["./slap", "--check", "--run", path]).returncode
        return "refused" if refused else f"{path}: the compiler: {made.stderr[:700].decode(errors='replace')}"
    why = harness.linked(made.stdout, to)
    if why:
        return f"{path}: {why}"
    got = run([to])
    if (got.returncode, got.stdout, got.stderr) != (want.returncode, want.stdout, want.stderr):
        with open(path) as f:
            return f"{path}:\n{f.read()[:1500]}\n  slap: {shown(want)}\n  compiled: {shown(got)}"
    os.remove(to)
    return "same"


def texts(programs, seed):
    import run_code, run_slap

    # the refusals hold the programs that stop too
    yield from (harness.given(c[0]) for c in run_slap.RUNS + run_slap.C if len(c[0]) < 200000)
    for s in range(seed, seed + programs):
        for make in (lambda: run_code.G(s).program(), lambda: run_slap.G(s).program(), lambda: run_slap.G(s, 1).program()):
            try:
                yield harness.given(make())
            except RecursionError:
                yield None


if __name__ == "__main__":
    programs, seed = int(sys.argv[1]) if len(sys.argv) > 1 else 100, int(sys.argv[2]) if len(sys.argv) > 2 else 0
    subprocess.run(["make", "-s", "slap-run.o"], check=True)
    with tempfile.TemporaryDirectory() as tmp:
        first = run(["./slap", "--run", OWN, OWN]).stdout
        why = harness.linked(first, f"{tmp}/compiler")
        assert not why, why
        compiler = [f"{tmp}/compiler"]
        assert run([*compiler, OWN]).stdout == first, "the compiler that compiler.slap made of itself writes another text than slap does with it"
        paths = sorted(glob.glob("examples/*-run.slap") + glob.glob("examples/euler/*.slap"))
        made = list(texts(programs, seed))
        for i, text in enumerate(t for t in made if t):
            paths.append(f"{tmp}/{i}.slap")
            with open(paths[-1], "w") as f:
                f.write(text)
        with ThreadPoolExecutor(os.cpu_count()) as ex:
            ends = list(ex.map(lambda p: differs(compiler, p[1], f"{tmp}/made{p[0]}"), enumerate(paths)))
    bad = [x for x in ends if x not in ("same", "refused", "skipped")]
    print("\n".join(bad[:12]))
    print(f"compiler-refs: {ends.count('same')} programs do the same, {len(bad)} differ, {ends.count('refused')} are refused by both, {ends.count('skipped')} meet a limit of slap's own, and {made.count(None)} were too deep to make")
    sys.exit(bool(bad))
