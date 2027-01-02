#!/usr/bin/env python3
"""examples/lib/qbe.slap writes what qbe takes: its self-test is a program for qbe that checks itself. And examples/compiler.slap makes programs of slap that do
what slap does: expect.slap, and some that stop. tests/compiler-refs.py runs many more, and the compiler on itself."""

import os, subprocess, sys, tempfile

sys.path.insert(0, os.path.dirname(__file__))
import harness

check, count = harness.make_check("compiler")

# what must print, or stop, as in slap itself: slots and large records that change while a name keeps them, in loops, branches and calls, and places in the text
RUNS = [
    """'big [{'n int 'at int 40 slots 'by float 'on bool}] type
'step [big int] [big int] (=i =b b b .n i add 'n set (i push) 'at edit (0.5 add) 'by edit (not) 'on edit b .n) effect def
{'n 1 'at 40 slots 'by 0.0 'on false} =first
0 first 5 (=i =b =all b i step all add swap) for print print first print
first =a a (7 push) 'at edit .at len a .at len print print
[1 2] [3 4] 3 (drop (9 0 put (fail) else drop) dip swap) for print print""",
    "'f [int] [int] (=n n 1 add f 1 add) effect def\n0 f print",
    "[10 20] list\n  5 nth print",
    "1 print 7 0\n  div print",
]


def compiled(path, to):
    r = subprocess.run(["./slap", "--run", "examples/compiler.slap", path], capture_output=True, timeout=60)
    check(f"compiler.slap on {path}", r.returncode == 0, r.stderr[-1500:].decode(errors="replace"))
    why = harness.linked(r.stdout, to)
    check(f"what compiler.slap makes of {path}", not why, why)
    return to


# mend.awk: 64-bit values in places of the frame past 32 KB, of which qbe stores half on a Mac
def far():
    wide = 1 << 32 | 1
    at, all_of = range(40), 0
    lines = ["export function w $main(w %c, l %v) {", "@s", "\t%b =l alloc8 40000", "\tcall $memset(l %b, w 1, l 40000)", "\tjnz %c, @one, @two", "@one", "\tjmp @on", "@two", "\tjmp @on", "@on"]
    lines += [f"\t%x{i} =l phi @one {wide + i}, @two {i}" for i in at] + ["\tcall $memset(l %b, w 2, l 40000)", "\t%n0 =l copy 0"]
    lines += [f"\t%n{i + 1} =l add %n{i}, %x{i}" for i in at] + [f"\t%bad =w cnel %n{len(at)}, {sum(wide + i for i in at)}", "\tret %bad", "}"]
    return "\n".join(lines) + "\n"


with tempfile.TemporaryDirectory() as tmp:
    with open("examples/qbe-run.slap") as f:
        r = subprocess.run(["./slap"], stdin=f, capture_output=True, timeout=60)
    check("qbe-run.slap", r.returncode == 0, r.stderr)
    for name, ssa, want in (("qbe-run", r.stdout, (0, b"qbe-selftest-ok\n")), ("mend", far().encode(), (0, b""))):
        why = harness.linked(ssa, f"{tmp}/{name}", run_time=False)
        check(name, not why, why)
        r = subprocess.run([f"{tmp}/{name}"], capture_output=True, timeout=60)
        check(name, (r.returncode, r.stdout) == want, f"exit {r.returncode} {r.stdout!r}")
    r = subprocess.run([compiled("tests/expect.slap", f"{tmp}/expect"), "hello", "world", f"{tmp}/made"], capture_output=True, text=True, timeout=60)
    check("expect.slap", (r.returncode, r.stdout, r.stderr) == (0, "expect-ok\n", ""), f"exit {r.returncode} {(r.stdout + r.stderr)[-500:]!r}")
    for i, text in enumerate(RUNS):
        with open(f"{tmp}/{i}.slap", "w") as f:
            f.write(harness.given(text))
        want, got = (subprocess.run(cmd, capture_output=True, text=True, timeout=60) for cmd in (["./slap", "--run", f"{tmp}/{i}.slap"], [compiled(f"{tmp}/{i}.slap", f"{tmp}/{i}")]))
        check(text, (got.returncode, got.stdout, got.stderr) == (want.returncode, want.stdout, want.stderr) and want.stdout + want.stderr, f"\nslap: {want}\ncompiled: {got}")
print(f"compiler: {count[0]} checks passed")
