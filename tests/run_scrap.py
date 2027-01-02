#!/usr/bin/env python3
"""examples/lib/scrap.slap on programs of each part of scrapscript, with a small language and a small yard of its own. tests/scrap-refs.py runs them in scrap itself.
What follows each --> is what the program prints, or how its error starts, and where that is."""

import os, subprocess, sys, tempfile

sys.path.insert(0, os.path.dirname(__file__))
import harness

check, count = harness.make_check("scrap")

# what scrap's own src/core.ss says of these names, or the same in fewer words
CORE = """{ each, fold, size, default, if, range, neg, keys, floor, split, iloop, char-at }
; each = f -> xs -> fold [] (acc -> x -> [..acc, f x]) xs
; fold = a -> f -> xs -> folding f a xs ; folding = f -> acc -> | [] -> acc | [x, ..rest] -> folding f (f acc x) rest
; size = xs -> xs |> (| [] -> 0 | _ -> $$size xs)
; default = d -> | #ok x -> x | ##no -> d
; if = | true -> a -> b -> a | false -> a -> b -> b
; range = n -> (go [] ; go = acc -> $$size acc == n |> | true -> acc | false -> go [..acc, $$size acc])
; neg = x -> 0 - x
; keys = $$to-pairs >> each _.l
; floor = x -> $$truncate x |> (t -> $$to-float t > x |> | true -> t - 1 | false -> t)
; split = | "" -> (_ -> "split: expected a non-empty delimiter" |> (| "" -> [])) | d -> t -> [d, t]
; iloop = init -> f -> (go f 0 init ; go = step -> i -> s -> step i s |> | #more next -> go step (i + 1) next | #done answer -> answer)
; char-at = i -> t -> $$byte-at i ($$text-bytes t) |> (| -1 -> [] | c -> [c])
"""
YARD = {"tt/shapes": "{ area, unit } ; area = { w, h } -> w * h * unit ! area { w = 2, h = 3 } == 7 ; unit = 1", "tt/trig": "{ sin } ; sin = x -> x * 2.0", "tt/broken": "{ a = 1"}
PROGRAMS = r"""
1 + 2 * 3 - 10 // 3 % 2 --> 6
2 ^ 10 + 7 // -2 --> 1021
7 / 2 --> 3.5
-7 % 3 --> 2
0.1 + 0.2 --> 0.30000000000000004
1.0 / 0.0 --> (1.0/0.0)
10.0 ^ 2.5 --> 316.227766016838
4611686018427387903 + 1 --> error: int `+` leaves the 63-bit range | 1:21
1 // 0 --> error: integer division by zero | 1:3
1 + 1.0 --> error: cannot apply `+` to an int and a float | 1:3
"a" ++ "b" ++ "\n\"é" --> "ab\n\"é"
"<`name`>" ; name = "x" --> "<x>"
[1, 2] ++ [3] --> [ 1, 2, 3 ]
[0, ..xs, ..xs, 9] ; xs = [1, 2] --> [ 0, 1, 2, 1, 2, 9 ]
{ ..a, y = 3, z = 4 } ; a = { x = 1, y = 2 } --> { x = 1, y = 3, z = 4 }
{ a = { b = [1] } }.a.b --> [ 1 ]
{ a = 1 }.b --> error: field `b` not found; the record has: a | 1:11
~[2 ' "b", 1 ' "a", 2 ' "c"] --> ~[1'"a", 2'"c"]
~[1 + 0 ' 1, 1 ' 2] --> error: two dict keys are one key: `1 + 0` and `1` |
$$insert (x -> x) 1 ~[] --> error: a dict key cannot hold a function | 1:1
$$get 2 ~[1 ' "a", 2 ' "b"] --> #ok "b"
$$update 1 (| #ok n -> #ok (n + 1) | ##no -> #ok 0) ~[1 ' 5] --> ~[1'6]
$$update 1 (_ -> ##no) ~[1 ' 5, 3 ' 4] --> ~[3'4]
$$update 1 (_ -> 7) ~[1 ' 5] --> error: $$update: expected the callback to answer `#ok value` | 1:1
#some (#none) --> #some #none
##none --> ##none
1 ' "a" ' true --> { l = 1, r = { l = "a", r = true } }
&"YWJj" --> &"YWJj"
&"YWJ" --> error: & expects canonical standard base64 | 1:2
[1 == 1, "a" /= "a", [1, 2] < [1, 3], "b" > "a", ~[1 ' 2] == ~[1 ' 2]] --> [ true, false, true, true, true ]
1 == 1.0 --> error: cannot compare an int with a float using `==` | 1:3
(x -> x) == 1 --> error: cannot compare a function with an int using `==` | 1:10
1 < "a" --> error: cannot order an int against text with `<` | 1:3
[true && false, false || true, false && 1 // 0 == 0] --> [ false, true, false ]
1 && true --> error: && left must be bool, got an int | 1:3
x + y ; x = y * 2 ; y = 3 --> 9
a ; { a, ..r } = { a = 1, b = 2 } --> 1
r ; { a, ..r } = { a = 1, b = 2 } --> { b = 2 }
x ; x = x + 1 --> error: cyclic dependency in binding `x` | 1:9
x ; x = 1 ; x = 2 --> error: cannot shadow `x` | 1:5
y --> error: undefined variable `y` | 1:1
(x + y \ { y = x + 1 }) \ { x = 1 } --> 3
(x \ { x = 2 }) \ { x = 1 } --> error: weak-let name `x` appears twice | 1:21
5 |> (x -> x * 2) |> (+ 1) --> 11
((+ 1) >> (* 2)) 3 --> 8
(a -> b -> a - b) 5 3 --> 2
(| 0 -> "zero" | n ? n < 0 -> "less" | _ -> "more") -4 --> "less"
(| 0 -> (| 0 -> "both" | _ -> "first") | _ -> (| 0 -> "second" | _ -> "none")) 0 1 --> "first"
[1, 2, 3, 4] |> (| [a, ..mid, z] -> { a, mid, z }) --> { a = 1, mid = [ 2, 3 ], z = 4 }
[1, 2] |> (| [] -> 0 | [_] -> 1 | [_, ...] -> 2) --> 2
{ l = 1, r = 2 } |> (a ' b -> a + b) --> 3
#pair [1, 2] |> (| #pair [a, b] -> a + b | #none -> 0) --> 3
{ a = 1, b = 2 } |> (| { a = 5, ... } -> 5 | { b, ... } -> b) --> 2
(| 1 -> 2) 3 --> error: pattern match failed on: 3 | 1:12
3 4 --> error: cannot apply `3` to `4` (not a function) | 1:3
([..a, ..b] -> a) [] --> error: a list pattern takes at most one `..`; this one has two | 1:10
each (x -> x * x) (range 4) --> [ 0, 1, 4, 9 ]
fold 0 (+) ["a"] --> error: cannot apply `+` to an int and text | 1:9
size "ab" --> error: | 1:1
split "" "a" --> error: | 1:1
[fold 0 (+), each, keys, f 1] ; f = a -> b -> a + b --> [ fold 0 (+), each, keys, b -> a + b ]
keys ~["b" ' 1, "a" ' 2] --> [ "a", "b" ]
$$iloop 1 (i -> s -> s > 100 |> | true -> #done { i, s } | false -> #more (s * 2)) --> { i = 7, s = 128 }
[$$char-at 0 "a", $$char-at 1 "a"] --> [ #ok [ 97 ], ##no ]
$$floor -1.5 --> -2
$$truncate 1e99 --> error: |
$$slice -2 9 [1, 2, 3] --> [ 2, 3 ]
$$from-bytes [104, 300] --> error: $$from-bytes: expected a byte (an int 0-255), got 300 | 1:1
[$$to-bytes &"/w==", $$float64-to-bytes 1.0] --> [ [ 255 ], [ 63, 240, 0, 0, 0, 0, 0, 0 ] ]
$$add 1 --> $$add 1
$$nope --> error: unknown rock `$$nope` | 1:1
c.foo 1 ; c = # | foo int | bar --> #foo 1
c.zap ; c = # | foo int | bar --> error: either has no variant `zap`; available variants: foo, bar | 1:3
c ; c = # | foo int | ..b ; b = # | bar --> # | foo int | bar
x ; x : int = 3 --> 3
-- a comment --< a block >-- 1 --> error: | 
1 -- the rest --> 1
x -> [x, (y -> y) 1, "`x`"] --> x -> [ x, (y -> y) 1, "" ++ x ++ "" ]
1 + --> error: unexpected end of input | 1:4
[1, 2 --> error: | 1:6
1 ? 2 --> error: unknown operator `?` in expression |
tt/embed.eval { x = 3 } "x + 1" --> #ok 4
tt/embed.eval {} "1 + x" --> #no "error: undefined variable \`x\`\n  --> <eval>:1:5\n     |\n   1 | 1 + x\n     |     ^"
tt/embed.eval {} "1 ! 1 == 2" --> #no "error: assertion failed\n  --> <eval>:1:10\n     |\n   1 | 1 ! 1 == 2\n     |          ^\n1 assertion failed"
tt/embed.eval {} 3 --> error: tt/embed.eval expects the source text, got an int | 1:1
"""
# ASan takes seconds for these
DEEP = r"""
f 200000 ; f = | 0 -> 0 | n -> 1 + f (n - 1) --> 200000
f 1 ; f = x -> 1 + f x --> error: maximum recursion depth exceeded | 1:20
loop 100000 0 ; loop = | 0 -> acc -> acc | n -> acc -> loop (n - 1) (acc + n) --> 5000050000
go 3000 [] |> size ; go = | 0 -> acc -> acc | n -> acc -> go (n - 1) [n, ..($$slice 0 9 acc), ..acc] --> 29975
go 3000 [] |> $$slice 0 2 ; go = | 0 -> acc -> acc | n -> acc -> go (n - 1) [n, ..acc] --> [ 1, 2 ]
"""
# those whose answer hangs on CORE or YARD
OWN = r"""
tt/shapes.area { w = 2, h = 5 } + tt/shapes.unit --> 11
$$sin 2.0 --> 4.0
tt/nope.x --> error: undefined variable `tt/nope` | 1:1
tt/broken --> error: | 1:8
"""
BATCH = """
'terminal platform  'files platform
"HERE/examples/lib/scrap.slap" import
[0 itob] list =END  [1 itob] list =WRONG
args 1 nth read (fail) else END split (=text
  ss-fresh (args 0 nth ss-core "<input>" text ss-program =said [said .out WRONG said .err END] "" join out) build drop) each
"""


def rows(table):
    return [[x.strip() for x in line.split("-->", 1)] for line in table.strip().split("\n")]


def holds(want, printed, wrong):
    if not want.startswith("error:"):
        return (printed, wrong) == (want, "")
    starts, _, place = want.rpartition("|")
    return not printed and wrong.startswith(starts.strip()) and (not place.strip() or f":{place.strip()}\n" in wrong)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as home:
        for name, text in [("src/core", CORE), *(("yard/" + n, t) for n, t in YARD.items())]:
            os.makedirs(os.path.dirname(f"{home}/{name}"), exist_ok=True)
            with open(f"{home}/{name}.ss", "w") as f:
                f.write(text)
        with open(f"{home}/batch.slap", "w") as f:
            f.write(BATCH.replace("HERE", os.path.relpath(".", os.path.realpath(home))))
        runs = []
        for b, table in ("./slap", rows(PROGRAMS + OWN[1:] + DEEP[1:])), ("./slap-asan", rows(PROGRAMS + OWN[1:])):
            with open(f"{home}/{b[2:]}.txt", "w") as f:
                f.write("\0".join(p for p, _ in table))
            with open(f"{home}/batch.slap") as f:
                runs.append((b, table, subprocess.Popen([b, home, f"{home}/{b[2:]}.txt"], stdin=f, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)))
        for b, table, p in runs:
            out, err = p.communicate(timeout=60)
            answers = [x.split("\1") for x in out.split("\0")[:-1]]
            check(f"{b} runs each program", p.returncode == 0 and len(answers) == len(table), (p.returncode, len(answers), err[-800:]))
            for (program, want), (printed, wrong) in zip(table, answers):
                check(program, holds(want, printed, wrong), (want, printed, wrong))
    print(f"scrap-ok {count[0]}")
