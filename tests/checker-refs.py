#!/usr/bin/env python3
"""examples/lib/checker.slap against the checker of slap.c: both must take and refuse the same programs, in the same words. They go over each refusal and
each run of run_slap.py and every example, and then over random programs, whose third kind is often wrong in which pile is which.

python3 tests/checker-refs.py [programs of each kind] [seed]"""

import glob, os, re, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor

os.chdir(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, "tests")
import harness

# what only slap.c has: limits that follow from its memory, and the search for the library that defines a word. The limit on a program's length is another number in each
ONLY_C = re.compile(r"more than (256 fields|64 )|a value here takes|too long to compile|defines it: import that file first")


# slap.slap up to where the program would be turned into instructions, for a pipe
def checker():
    with open("examples/slap.slap") as f:
        text = f.read()
    end = "-- ===== from the tree to instructions ====="
    assert text.count(end) == 1, end
    return text[: text.index(end)].replace('"./lib/', '"./examples/lib/') + "FOUND .uses len drop\n"


# the first thing that is wrong, without the place of the word that says so and the line that it shows
def said(r, path):
    text = re.sub(r"^-- ", "", r.stderr.split("\n\n")[0].strip())
    return "" if r.returncode == 0 else text[text.index(path) :].replace(path + ", ", "") if path in text else text


def differs(check, path):
    run = lambda *cmd, **k: said(subprocess.run(cmd, capture_output=True, text=True, errors="replace", timeout=60, **k), path)
    want, got = run("./slap", "--check", "--run", path), run("./slap", path, input=check, bare=True)
    if got == want or (want and got and ONLY_C.search(got)) or ONLY_C.search(want):
        return None
    return f"{path}:\n  slap.c: {want[:500] or 'takes it'}\n  checker.slap: {got[:500] or 'takes it'}"


def compare(programs, seed, tmp):
    import run_code, run_slap

    texts = [c[0] for c in run_slap.C + run_slap.RUNS if len(c[0]) < 200000]
    for s in range(seed, seed + programs):
        for make in (lambda: run_code.G(s).program(), lambda: run_slap.G(s).program(), lambda: run_slap.G(s, 1).program()):
            try:
                texts.append(make())
            except RecursionError:
                pass
    paths = sorted(glob.glob("examples/**/*.slap", recursive=True))
    for i, text in enumerate(texts):
        paths.append(f"{tmp}/{i}.slap")
        with open(paths[-1], "w") as f:
            f.write(harness.given(text))
    with ThreadPoolExecutor(os.cpu_count()) as ex:
        return len(paths), [x for x in ex.map(lambda p: differs(checker(), p), paths) if x]


if __name__ == "__main__":
    programs, seed = int(sys.argv[1]) if len(sys.argv) > 1 else 200, int(sys.argv[2]) if len(sys.argv) > 2 else 0
    with tempfile.TemporaryDirectory() as tmp:
        n, bad = compare(programs, seed, tmp)
    print("\n".join(bad[:20]))
    print(f"checker-refs: {n} programs, {len(bad)} differ")
    sys.exit(bool(bad))
