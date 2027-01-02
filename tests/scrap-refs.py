#!/usr/bin/env python3
"""examples/lib/scrap.slap against scrap itself: the programs of run_scrap.py and of scrap's own tests/answers.txt, and random ones, must print the same value or
both fail. One in 16 must also have the same type, or the same type error. A run takes a third of the answers, by its seed.

python3 tests/scrap-refs.py path/to/scrap [programs] [seed]    (scrap is built there, as build/scrap)"""

import os, random, re, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor

os.chdir(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, "tests")
import run_scrap

NAMES = "abcdefgh"


# A program of one type after another, so that scrap's checker takes most of them. A scope is a list of names with their types
class G:
    def __init__(self, seed):
        self.r = random.Random(seed)

    def of(self, kind, scope, deep):
        r = self.r
        here = [n for n, k in scope if k == kind]
        if here and r.random() < 0.4:
            return r.choice(here)
        if deep <= 0:
            return self.plain(kind)
        e = lambda k: self.of(k, scope, deep - 1)
        pick = r.random()
        if pick < 0.12:  # a chain, whose names may use each other in any order
            names = r.sample(NAMES, r.randint(1, 3))
            inner = scope_with(scope, [(n, r.choice(KINDS)) for n in names])
            links = [f"{n} = {self.of(k, [x for x in inner if x[0] not in names[i:]], deep - 1)}" for i, (n, k) in enumerate(inner[-len(names) :])]
            r.shuffle(links)
            return "(" + " ; ".join([self.of(kind, inner, deep - 1), *links]) + ")"
        if pick < 0.2:
            n, k = r.choice(NAMES), r.choice(KINDS)
            return f"({self.of(kind, scope_with(scope, [(n, k)]), deep - 1)} \\ {{ {n} = {e(k)} }})"
        if pick < 0.28:
            return f"(if {self.in_brackets(e('bool'))} {self.in_brackets(e(kind))} {self.in_brackets(e(kind))})"
        if pick < 0.42:
            return self.match(kind, scope, deep)
        if pick < 0.48:
            return f"({{ {r.choice(['a', 'z'])} = {e(kind)}, q = {e(r.choice(KINDS))} }} |> ({{ q = _, ..r }} -> r) |> ({{ a = v, ... }} -> v | {{ z = v, ... }} -> v))".replace("({ a = v", "(| { a = v")
        if pick < 0.54:
            return f"(nth {self.in_brackets(e('int'))} {self.in_brackets(e('list ' + kind) if 'list ' + kind in KINDS else '[' + e(kind) + ']')} |> default {self.in_brackets(e(kind))})"
        return getattr(self, kind.replace(" ", "_"))(scope, deep, e)

    def in_brackets(self, text):
        return text if re.fullmatch(r"[\w.]+|\[[^\[\]]*\]|\([^()]*\)", text) else f"({text})"

    def plain(self, kind):
        r = self.r
        if kind == "int":
            return str(r.choice([0, 1, 2, 3, 7, 10, 255, 4611686018427387903])) if r.random() < 0.8 else f"(0 - {r.randint(0, 9)})"
        if kind == "float":
            return r.choice(["0.0", "1.0", "0.5", "2.25", "1e30".replace("1e30", "1000000.5"), "(0.0 - 1.5)", "3.0"])
        if kind == "text":
            return r.choice(['""', '"a"', '"ab"', '"é"', '"a,b"', '"x\\ny"', '"zoo"'])
        if kind == "bool":
            return r.choice(["true", "false"])
        if kind == "list int":
            return r.choice(["[]", "[1]", "[3, 1, 2]", "[0, 5, 5]"])
        if kind == "list text":
            return r.choice(["[]", '["a"]', '["b", "a", "b"]'])
        if kind == "pair":
            return f"(1 ' {self.plain('text')})"
        if kind == "tag":
            return r.choice(["##none", "#some 1", "#some 5"])
        if kind == "dict":
            return r.choice(["~[]", "~[1 ' \"a\"]", '~[2 \' "b", 1 \' "a"]'])
        if kind == "bytes":
            return r.choice(['&""', '&"YWJj"', '&"/w=="'])
        return r.choice(["(x -> x)", "(+ 1)", "(x -> x * 2)", "(| 0 -> 1 | n -> n - 1)"])

    def match(self, kind, scope, deep):
        r, arms = self.r, []
        k = r.choice(KINDS[:-1])
        for _ in range(r.randint(1, 3)):
            pattern, names = self.pattern(k)
            inner = scope_with(scope, names)
            guard = f" ? {self.of('bool', inner, deep - 2)}" if r.random() < 0.3 else ""
            arms.append(f"{pattern}{guard} -> {self.of(kind, inner, deep - 1)}")
        if r.random() < 0.9:
            arms.append(f"_ -> {self.of(kind, scope, deep - 1)}")
        return f"({self.of(k, scope, deep - 1)} |> (| {' | '.join(arms)}))"

    def pattern(self, kind):
        r = self.r
        n, m = r.sample(NAMES, 2)
        if r.random() < 0.25:
            return n, [(n, kind)]
        if kind in ("int", "text", "bool"):
            return self.plain(kind).replace("(0 - ", "-").replace(")", "") if kind == "int" else self.plain(kind), []
        if kind.startswith("list"):
            of = kind[5:]
            return r.choice([("[]", []), (f"[{n}]", [(n, of)]), (f"[{n}, ..{m}]", [(n, of), (m, kind)]), (f"[..{n}, {m}]", [(n, kind), (m, of)]), (f"[_, ..{n}, {self.plain(of).strip('()').replace('0 - ', '-')}]", [(n, kind)]), (f"[{n}, ...]", [(n, of)])])
        if kind == "pair":
            return r.choice([(f"{n} ' {m}", [(n, "int"), (m, "text")]), (f"{{ l = {n}, ... }}", [(n, "int")]), (f"{{ r = {n}, l = 1 }}", [(n, "text")])])
        if kind == "tag":
            return r.choice([("##none", []), (f"#some {n}", [(n, "int")]), ("#some 5", [])])
        return n, [(n, kind)]

    def int(self, scope, deep, e):
        r, b = self.r, self.in_brackets
        return r.choice([
            lambda: f"({e('int')} {r.choice(['+', '-', '*', '+', '-'])} {e('int')})", lambda: f"({e('int')} {r.choice(['//', '%'])} {e('int')})", lambda: f"(size {b(e('list int'))})",
            lambda: f"({e('list int')} |> fold {b(e('int'))} {r.choice(['(+)', '(a -> b -> a - b)', 'max'])})", lambda: f"({b(e('fn'))} {b(e('int'))})", lambda: f"(text-len-bytes {b(e('text'))})",
            lambda: f"(truncate {b(e('float'))})", lambda: f"({b(e('pair'))}).l", lambda: f"(size-dict {b(e('dict'))})", lambda: f"(text-to-int {b(e('text'))} |> default 9)", lambda: f"({r.randint(0, 9)} ^ {r.randint(0, 12)})",
            lambda: f"(loop {b(e('int'))} (s -> s > 40 |> | true -> #done s | false -> #more (s * 2 + 50)))", lambda: f"(size (to-bytes {b(e('bytes'))}))"])()  # fmt: skip

    def float(self, scope, deep, e):
        r, b = self.r, self.in_brackets
        return r.choice([
            lambda: f"({e('float')} {r.choice('+-*/')} {e('float')})", lambda: f"(to-float {b(e('int'))})", lambda: f"({r.choice(['sqrt', 'sin', 'cos', 'tan', 'atan', 'abs', 'log'])} {b(e('float'))})",
            lambda: f"({e('float')} ^ {r.choice(['2.0', '0.5', '1.5', '(0.0 - 1.0)', '2.7'])})", lambda: f"(text-to-float {b(e('text'))} |> default 1.25)"])()  # fmt: skip

    def text(self, scope, deep, e):
        r, b = self.r, self.in_brackets
        return r.choice([
            lambda: f"({e('text')} ++ {e('text')})", lambda: f"(int-to-text {b(e('int'))})", lambda: f"(join {b(e('text'))} {b(e('list text'))})", lambda: f"({b(e('pair'))}).r", lambda: f'"<`{r.choice([n for n, k in scope if k == "text"] or ["nl"])}`>"' if [n for n, k in scope if k == "text"] else '"-"',
            lambda: f"(slice-text {r.randint(-3, 3)} {r.randint(-2, 5)} {b(e('text'))})", lambda: f"(get {b(e('int'))} {b(e('dict'))} |> default \"?\")", lambda: f"(replace \"a\" {b(e('text'))} {b(e('text'))})", lambda: f"(base64-encode {b(e('bytes'))})"])()  # fmt: skip

    def bool(self, scope, deep, e):
        r, k = self.r, self.r.choice(["int", "float", "text", "list int"])
        return r.choice([
            lambda: f"({e(k)} {r.choice(['<', '>', '<=', '>=', '==', '/='])} {e(k)})", lambda: f"({e('bool')} {r.choice(['&&', '||'])} {e('bool')})", lambda: f"(not {self.in_brackets(e('bool'))})",
            lambda: f"({e(r2)} {r.choice(['==', '/='])} {e(r2)})" if (r2 := r.choice(["pair", "tag", "dict", "bool", "bytes", "list text"])) else ""])()  # fmt: skip

    def list_int(self, scope, deep, e):
        r, b = self.r, self.in_brackets
        return r.choice([
            lambda: f"[{', '.join(r.choice(['', '', '..']) and '..' + b(e('list int')) or e('int') for _ in range(r.randint(0, 3)))}]", lambda: f"({e('list int')} ++ {e('list int')})", lambda: f"({e('list int')} |> each {b(e('fn'))})",
            lambda: f"({e('list int')} |> sort {b(e('fn'))})", lambda: f"({e('list int')} |> filter (x -> x > {e('int')}))", lambda: f"(slice {r.randint(-3, 3)} {r.randint(-2, 4)} {b(e('list int'))})", lambda: f"(range {r.randint(0, 9)})",
            lambda: f"(reverse {b(e('list int'))})", lambda: f"(to-bytes {b(e('bytes'))})", lambda: f"(keys {b(e('dict'))})"])()  # fmt: skip

    def list_text(self, scope, deep, e):
        r, b = self.r, self.in_brackets
        return r.choice([lambda: f"(split \",\" {b(e('text'))})", lambda: f"({e('list int')} |> each int-to-text)", lambda: f"[{e('text')}, ..{b(e('list text'))}]", lambda: f"(values {b(e('dict'))})", lambda: f"(lines {b(e('text'))})"])()

    def pair(self, scope, deep, e):
        return self.r.choice([lambda: f"({e('int')} ' {e('text')})", lambda: f"{{ l = {e('int')}, r = {e('text')} }}", lambda: f"{{ ..{self.in_brackets(e('pair'))}, l = {e('int')} }}"])()

    def tag(self, scope, deep, e):
        b = self.in_brackets
        return self.r.choice([lambda: f"(#some {b(e('int'))})", lambda: f"({e('list int')} |> (| [] -> ##none | [x, ...] -> #some x))"])()

    def dict(self, scope, deep, e):
        r, b = self.r, self.in_brackets
        return r.choice([
            lambda: f"(insert {b(e('int'))} {b(e('text'))} {b(e('dict'))})", lambda: f"~[{r.randint(0, 3)} ' {e('text')}, {r.randint(4, 9)} ' {e('text')}]",
            lambda: f"($$update {b(e('int'))} (| #ok t -> #ok (t ++ {e('text')}) | ##no -> {r.choice(['##no', '#ok \"new\"'])}) {b(e('dict'))})", lambda: f"({e('list int')} |> each (k -> k ' {e('text')}) |> from-pairs)"])()  # fmt: skip

    def bytes(self, scope, deep, e):
        return self.r.choice([lambda: f"($$text-bytes {self.in_brackets(e('text'))})", lambda: f"(from-bytes ({e('list int')} |> each (x -> x % 256)))"])()

    def fn(self, scope, deep, e):
        n = self.r.choice(NAMES)
        body = self.of("int", scope_with(scope, [(n, "int")]), deep - 1)
        return self.r.choice([lambda: f"({n} -> {body})", lambda: f"({e('fn')} >> {e('fn')})", lambda: f"(| 0 -> {e('int')} | {n} -> {body})", lambda: f"({self.r.choice('+-*')} {e('int')})"])()


KINDS = ["int", "float", "text", "bool", "list int", "list text", "pair", "tag", "dict", "bytes", "fn"]


def scope_with(scope, names):
    return [x for x in scope if x[0] not in {n for n, _ in names}] + names


# Lists that grow at both ends from older ones, each of which must still be as it was. The sizes lie about those at which scrap.slap keeps a list in another way
SIZES = [0, 1, 2, 3, 7, 8, 9, 10, 15, 16, 17, 31, 32, 33, 63, 64, 65, 66, 127, 128, 129, 140]


def lists(seed):
    r, steps, size, count = random.Random(seed), [], {}, [0]

    def new(n):
        count[0] += n
        return f"range-from {count[0] - n} {count[0]}"

    def items(n):
        count[0] += n
        return ", ".join(str(i) for i in range(count[0] - n, count[0]))

    def step(text, n):
        size[f"v{len(steps)}"] = n
        steps.append((f"v{len(steps)}", text))

    for _ in range(r.randint(1, 3)):
        n = r.choice(SIZES)
        step(r.choice([f"{new(n)}", f"fold [] (a -> x -> [..a, x]) ({new(n)})", f"fold [] (a -> x -> [x, ..a]) ({new(n)})"]), n)
    for _ in range(r.randint(10, 40)):
        v, w = r.choice(list(size)[-4:] if r.random() < 0.6 else list(size)), r.choice(list(size)[-3:] if r.random() < 0.5 else list(size))
        n, m, q, i = size[v], size[w], r.choice([1, 1, 1, 2, 3, 7, 8, 9, r.choice(SIZES)]), r.choice([0, 1, r.choice(SIZES)])
        i, j = min(i, n), max(min(i, n), min(n, r.choice([n, n - 1, i + r.choice(SIZES)])))
        if r.random() < 0.3:
            i, j = n - (j - i), n
        choices = [(f"[{items(q + 1)}, ..{v}]", n + q + 1), (f"[..{v}, {items(q + 1)}]", n + q + 1), (f"{v} ++ {new(q).join('()')}", n + q), (f"{new(q).join('()')} ++ {v}", n + q)]
        choices += [(f"$$slice {i} {j} {v}", j - i)] * 2 + [(f"({v} |> (| [_, ..r] -> r | _ -> []))", max(0, n - 1)), (f"({v} |> (| [..r, _] -> r | _ -> []))", max(0, n - 1))]
        choices += [(f"({v} == {w} |> (_ -> {w}))", m), (f"(nth {r.randint(0, n)} {v} |> (_ -> {v}))", n), (f"fold {v} (a -> x -> {r.choice(['[..a, x]', '[x, ..a]'])}) (range {q})", n + q)]
        if n + m < 700:
            choices += [(f"{v} ++ {w}", n + m), (f"{v} ++ {v}", 2 * n), (f"[..{v}, 7, ..{w}]", n + m + 1)]
        # a part of a list that is a row by then, twice
        choices += [(f"({v} == {v} |> (_ -> $$slice {i} {j} {v} |> (y -> {r.choice(['y ++ y', 'y ++ [7] ++ y', '[..y, 7, ..y]'])} |> (z -> {r.choice(['z', '[..z, 7]', '[7, ..z]'])} |> (u -> u == u |> (_ -> z))))))", 2 * (j - i))] * 2
        step(*r.choice(choices))
    return "\n".join(f"{text} |> ({v} ->" for v, text in steps) + f" [{', '.join(r.sample(list(size), len(size)))}]" + ")" * len(steps)


# NOTE: A number may differ in its last digits where `$$log` or a power is in the program, since scrap has a log of its own. Alternative: its table of 128 rows in slap too
def rounded(text, program):
    return re.sub(r"\d+\.\d+", lambda m: f"{float(m[0]):.13g}", text) if re.search(r"log|\^", program) else text


def run(cmd, path, scrap):
    with open(path) as f:
        r = subprocess.run(cmd, stdin=f, capture_output=True, timeout=60, env=dict(os.environ, SCRAP_YARD=f"{scrap}/yard"))
    return r.returncode, r.stdout.decode(errors="replace").strip(), r.stderr.decode(errors="replace").strip()


# None when both print the same or both fail
def differs(scrap, path):
    with open(path) as f:
        program = f.read()
    want, got = run([f"{scrap}/build/scrap"], path, scrap), run(["./slap", scrap, path], "examples/scrap-run.slap", scrap)
    said = "error: " in got[2] or " failed" in got[2]
    if (want[0] and got[0] and said) or (want[0], rounded(want[1], program)) == (got[0], rounded(got[1], program)):
        return None
    return f"{program[:1500]}\n  scrap: {want[0]} {want[1][:300]}{want[2][:400]}\n  scrap.slap: {got[0]} {got[1][:300]}{got[2][:400]}"


def differs_in_type(scrap, path):
    want, got = run([f"{scrap}/build/scrap", "infer"], path, scrap), run(["./slap", scrap, path], "examples/scrap-infer.slap", scrap)
    if want[1] == got[1] and want[2] in got[2] and bool(want[0]) == bool(got[0]):
        return None
    return f"{path}, its type\n  scrap: {want[1][:400]}{want[2][:400]}\n  scrap.slap: {got[1][:400]}{got[2][:400]}"


# what run_scrap.py expects is what scrap says
def expected(scrap, path, want):
    _, printed, wrong = run([f"{scrap}/build/scrap"], path, scrap)
    return None if run_scrap.holds(want, printed, wrong + "\n" if wrong else "") else f"{path}: run_scrap.py expects {want}\n  scrap: {printed[:300]}{wrong[:400]}"


if __name__ == "__main__":
    scrap, programs, seed = os.path.abspath(sys.argv[1]), int(sys.argv[2]) if len(sys.argv) > 2 else 1000, int(sys.argv[3]) if len(sys.argv) > 3 else 0
    with open(f"{scrap}/tests/answers.txt") as f:
        texts = [re.sub(r"\\(.)", lambda m: {"n": "\n", "t": "\t"}.get(m[1], m[1]), line.split("\t")[0]) for line in f][seed % 3 :: 3]
    for s in range(seed, seed + programs // 2):
        g = G(s)
        texts.append(g.of(g.r.choice(KINDS[:-1]), [], g.r.randint(2, 6)))
        texts.append(lists(s))
    table = run_scrap.rows(run_scrap.PROGRAMS + run_scrap.DEEP[1:])
    with tempfile.TemporaryDirectory() as tmp, ThreadPoolExecutor(os.cpu_count() // 2) as ex:

        def file(i, text):
            with open(f"{tmp}/{i}.ss", "w") as f:
                f.write(text + "\n")
            return f.name

        out = list(ex.map(lambda x: expected(scrap, file(f"row{x[0]}", x[1][0]), x[1][1]), enumerate(table)))
        out += ex.map(lambda x: differs(scrap, file(*x)), enumerate(texts))
        out += ex.map(lambda i: differs_in_type(scrap, f"{tmp}/{i}.ss"), range(seed % 16, len(texts), 16))
    bad = [x for x in out if x]
    print("\n".join(bad[:20]), f"{len(out)} programs, {len(bad)} differ", sep="\n")
    sys.exit(bool(bad))
