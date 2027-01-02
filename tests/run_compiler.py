#!/usr/bin/env python3
"""examples/lib/qbe.slap writes what qbe takes: its self-test is a program for qbe that checks itself. And examples/compiler.slap makes programs of slap that do
what slap does: expect.slap, and some that stop. tests/compiler-refs.py runs many more, and the compiler on itself."""

import os, subprocess, sys, tempfile

sys.path.insert(0, os.path.dirname(__file__))
import harness

check, count = harness.make_check("compiler")

# 18 ints and 6 floats, each of which takes the next one's place and some of what is in use outside
TURN = (" ".join(f"=v{k}" for k in reversed(range(24))) + " " + " ".join(f"v{(k + 1) % 18} " + " ".join(f"i{u} bxor" for u in range(k, 26, 18)) for k in range(18))
  + " " + " ".join(f"v{18 + (k + 1) % 6} " + " ".join(f"f{u} add" for u in range(k, 16, 6)) for k in range(6)))
# what must print, or stop, as in slap itself: slots and large records that change while a name keeps them, in loops, branches and calls, and places in the text
RUNS = [
    """'big [{'n int 'at int 40 slots 'by float 'on bool}] type
'step [big int] [big int] (=i =b b b .n i add 'n set (i push) 'at edit (0.5 add) 'by edit (not) 'on edit b .n) effect def
{'n 1 'at 40 slots 'by 0.0 'on false} =first
0 first 5 (=i =b =all b i step all add swap) for print print first print
first =a a (7 push) 'at edit .at len a .at len print print
[1 2] [3 4] 3 (drop (9 0 put (fail) else drop) dip swap) for print print""",
    # what an edit or an ask leaves of a large record's field stays as it was
    """{'xs 16 slots} (dup 3 push) 'xs edit print print
{'xs 16 slots} (dup) 'xs ask =a (3 push) 'xs edit print a print
{'xs 16 slots 1 push} (16 slots 9 push) 'xs edit print print
{'big 24 slots 1 push 'p {'a 4 slots 1 push 'b 4 slots 2 push}} (=p {'a p .b 'b p .a}) 'p edit print""",
    # qbe 1.3 put the load of a stack's end before a store to it, in a function that has a block that never runs
    """'f [int list] [int list] () effect def
"q" 1 take drop
pile (5 push) build f 4 (=i pile (i int-str push) build drop) for pile (1 push) build 2 get (drop 3) else drop print
'g [int] [] (=n n n neq ("x" print) when
  pile (5 push) build f 4 (=i pile (i int-str push) build drop) for pile (1 push) build =l n n neq (l 2 nth print) when print) effect def 7 g""",
    # more variables that change places than there are registers, of each kind
    "{'n 7} .n =n " + " ".join("(" + " ".join(f"n {k} mul {make}" for k in range(40)) + " 101 (=i " + " ".join(f"=v{k}" for k in reversed(range(40))) + " pile (i push) build drop "
      + " ".join(f"v{(k * 7 + 3) % 40}" for k in range(40)) + ") for " + "print " * 40 + ") apply" for make in ("", "itof", "3 mod 1 eq")),
    "'f [int] [int] (=n n 1 add f 1 add) effect def\n0 f print",
    # a loop inside a loop, which leaves values where they are and moves others, and a record with more fields that change in a turn than qbe can move at once
    ''''f [int] [] (=a false "s1" 2.5 12 a 4 lt "s5" "s6" a 7 lt true a a itof "s11" "s12" a itof a int-str 96 103 17.5 a -0.0 a 138 a itof 22.25 mul a itof 23.25 mul 159 "s25" false 5 (=i V
  i 1 eq (v0) (v4) if i 0 eq (v5) (v14) if v2 v3 v4 v1 v25 v7 v8 v9 v10 v11 v6 v13 v12 v15 i v17 v18 v19 v20 v21 v22 v23 v24 v14 v26 1 (=j W
  w0 w1 i 1 eq (w22) (w17) if w9 w7 i 1 eq (w5) (w11) if w6 w4 w26 w15 w19 w11 w12 w10 w14 w16 w18 w17 w20 w23 w21 w24 w13 w2 w3 w25 w8) for) for print print print print print print print print print print print print print print print print print print print print print print print print print print print) effect def 3 f'''.replace("V", " ".join(f"=v{k}" for k in reversed(range(27)))).replace("W", " ".join(f"=w{k}" for k in reversed(range(27)))),
    "{" + " ".join(f"'a{k} {k}" for k in range(90)) + "} 100 (=i " + " ".join(f"'a{(k * 7 + 1) % 90} of =v{k}" for k in range(90)) + " " + " ".join(f"(v{k} add i bxor) 'a{k} edit" for k in range(90)) + ") for print",
    # blocks that change places where ways meet, and then change, in a loop and under an ask
    """{'a 1 'b 20 slots} {'a 2 'b 20 slots} 3 (=i i 1 eq (swap) () if (5 push) 'b edit) for print print
4 slots 7 push 4 slots 9 push 3 (=i i 1 eq (swap) () if 1 (=j =q =p p q) for) for print print
'two [int 9 slots int 9 slots int] [int 9 slots int 9 slots] (0 eq () (swap) if 1 (=j =q =p p q) for) effect def 9 slots 7 push 9 slots 9 push 1 two print print
{'f {'v 16 slots 1 push} 'n 1} 2 (=i (i 1 eq (drop {'v 16 slots 4 push}) () if (9 push) 'v edit {'v 16 slots 5 push} swap) 'f ask print) for print""",
    # what qbe 1.3 has no room for, or no instruction: more blocks that ways leave than it can move, ints and floats that turn while others are in use, and a swap it sees through `1 mul`
    f"""'f [int] [] (=i {" ".join(f"2 slots {k} push =l{k}" for k in range(64))} {" ".join(f"l{k}" for k in range(64))} i 1 eq ({" ".join(f"=m{k}" for k in reversed(range(64)))} {" ".join(f"m{(k + 1) % 64}" for k in range(64))}) () if {"print " * 64}) effect def 1 f
'g [int] [] (=a {" ".join(f"a {k} add =i{k}" for k in range(26))} {" ".join(f"a itof {k}.5 mul =f{k}" for k in range(16))} {" ".join(f"a {k} mul" for k in range(18))} {" ".join(f"a itof {k}.25 mul" for k in range(6))} a (=z {TURN} 2 (=w {TURN.replace("v", "w")}) for) for {"print " * 24}) effect def 2 g 5 g
'h [int] [] (=a {" ".join(f"a {k} mul" for k in range(28))} a (=z {" ".join(f"=x{k}" for k in reversed(range(28)))} {" ".join(f"x{k ^ 1} 1 mul" for k in range(28))}) for {"print " * 28}) effect def 3 h""",
    "'zero [bool] [float] ((-0.0) (0.0) if) effect def true zero float-bits print false zero float-bits print 0.0 3 (=i drop i 1 eq (-0.0) (0.0) if) for float-bits print",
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
