#!/usr/bin/env python3
"""Compares examples/lib/lil.slap with lilt, Decker's own Lil in C, output for output.
Not part of make test, since it needs Decker's source.

    python3 tests/decker-refs.py path/to/decker [programs] [seed]

It builds lilt in a scratch directory. Then it runs on both: Decker's tests, and random programs, each of which shows some
values. What a test does with an image, a sound, an array or rich text is left out, since those come with the decks."""

import os, random, re, shutil, subprocess, sys, tempfile, time

os.chdir(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
if len(sys.argv) < 2 or not os.path.isfile(sys.argv[1] + "/c/lilt.c"):
    sys.exit("decker-refs: expected the path of Decker's source folder, with a c/lilt.c in it, got " + repr(sys.argv[1:2]))
PROGRAMS = int(sys.argv[2]) if len(sys.argv) > 2 else 300
SEED = int(sys.argv[3]) if len(sys.argv) > 3 else 1
NEEDS_DECKS = {"rtext.lil": "rtext and image"}  # whole tests of an interface that lil.slap does not have
NEEDS_DECKS_PART = re.compile(r"\b(image|sound|array)\[|\brtext\.|\b(img|snd)\[|%%IMG")
bad = lost = 0


def run(argv, cwd, stdin):
    start = time.monotonic()
    with open(stdin) as f:
        r = subprocess.run(argv, stdin=f, capture_output=True, timeout=20, cwd=cwd)
    return r.stdout, r.stderr, r.returncode, time.monotonic() - start


def compare(name, path, cwd, build="slap"):
    """Runs a program on both, and gives the seconds that each took. lilt ends with 0 when a program does not parse, and slap with 1, after the same message."""
    global bad, lost
    want, why, want_code, c_seconds = run([LILT, path], cwd, os.devnull)
    if want_code < 0 or b"<NULL>" in want:  # lilt read past its memory, so it says nothing
        lost += 1
        return c_seconds, 0
    got, error, code, seconds = run([os.path.abspath(build), path], cwd, "examples/lil-run.slap")
    if got != want or why.strip() not in error or bool(why or want_code) != bool(code):
        bad += 1
        a, b = want.decode("latin-1").split("\n"), got.decode("latin-1").split("\n")
        at = next((i for i, (x, y) in enumerate(zip(a, b)) if x != y), min(len(a), len(b)))
        print(f"{name}: differs from line {at + 1} on\n  C    {a[at:at + 2]} {why.decode().strip()[:200]}\n  slap {b[at:at + 2]} {error.decode().strip()[:300]}")
    return c_seconds, seconds


WORDS = ["", "a", "B", "abc", "Hello", " two words ", "12", "-3.5", "0x1F", "a,b", "one\\ntwo", "x-y-z", "\\\"q\\\"", "zz"]
NAMES = ["a", "b", "c", "k"]
ONE = ["-", "!", "floor ", "ceil ", "cos ", "sin ", "tan ", "sqrt ", "unit ", "trim ", "sum ", "prod ", "raze ", "max ", "min ", "count ", "first ", "last ", "flip ", "keys ", "list ",
       "rows ", "cols ", "table ", "typeof ", "mag ", "heading ", "rev ", "distinct "]
TWO = ["+", "-", "*", "/", "%", "<", ">", "=", "&", "|", "~", ",", " split ", " fuse ", " dict ", " take ", " drop ", " in ", " unless ", " limit ", " like ", " fill ", " join ", " window ", " parse ", " format "]
SIZED = {" take ", " limit ", " window ", " join "}  # a large number there fills the memory, so it stays small
PATTERNS = ["%i", "%s", "%f", "%j", "%J", "%b", "%h", "%05i", "%-6s|", "%6s|", "%.2f", "%8.3f", "%c", "%C", "%l", "%u", "%q", "%a", "%v", "%r", "%i,%s", "%[x]i %[y]s", "%%", "%*s", "%2i%3s", "%o", "%H", "%e", "%p", "%r"]
CSV = ["a,b\\n1,2\\n3,x", "a\\n\\n1", "a, b\\n\\\"x,y\\\", 2", "a,b\\n1\\n2,3,4\\n", "", "one", "a,a\\n1,2", ",\\n,", "x,y,z\\n1,true,{\\\"a\\\":1}"]
XML = ["<a>b</a>", "<a b='c' d>x &amp; y<e/></a>", "x < y", "<a><b>1</b> <b>2</b></a>", "<!-- c --><p q=r>", "a  b\\n c&lt;", "<A B=\\\"1\\\"/>tail", "</x>y", "<![CDATA[<z>]]>"]
ODD = ["end", "do", "(", ")", "[", "]", "\"", "`", ":", ".", "..", "@", "$", "where", "from", "#", "\\q", "-", "while ", "else ", "on ", "send ", "with "]
LIKES = ["*", "a*", "*c", ".", "#", "a.c", "*b*", "`*", "", "abc"]


# NOTE: lilt is built with the merge sort of slap's prelude in place of qsort. Of a list and an atom, each can be less than the
# other for orderby, and numbers and texts can go in a circle: "10" < "9" as texts, and "9" < 9.5 < "10" as numbers. Then the
# order that qsort gives is its own: with libc's mergesort, lilt itself prints other rows.
# Where the order is a real one, each sort gives the same rows, since orderby never calls two rows equal. Alternative: leave
# out each program that sorts such values. It also leaves out what the rest of the program shows.
SORT = """#include <stdlib.h>
#include <string.h>
static void merge_sort(void*xs,size_t n,size_t size,int(*order)(const void*,const void*)){
	char*from=xs,*half=malloc(n*size+1),*to=half;
	for(size_t w=1;w<n;w*=2){
		for(size_t lo=0;lo<n;lo+=2*w){
			size_t mid=lo+w<n?lo+w:n,hi=mid+w<n?mid+w:n,i=lo,j=mid;
			for(size_t k=lo;k<hi;k++){
				int left=i<mid&&(j>=hi||order(from+i*size,from+j*size)<=0);
				memcpy(to+k*size,from+(left?i++:j++)*size,size);
			}
		}
		char*t=from;from=to,to=t;
	}
	if(from!=xs)memcpy(xs,from,n*size);
	free(half);
}
#define qsort merge_sort
"""


class Maker:
    def __init__(self, rng):
        self.rng = rng

    def number(self):
        return self.rng.choice(["0", "1", "2", "3", "-1", "7", "0.5", "-2.25", "12.5", "100", "1000000", "-4", ".1", "3.14159"])

    def small(self):
        return self.rng.choice(["0", "1", "2", "3", "5", "-1", "-2", "2.5"])

    def text(self):
        return '"' + self.rng.choice(WORDS) + '"'

    def atom(self):
        r = self.rng
        return r.choice([self.number, self.text, self.number, lambda: r.choice(NAMES), lambda: "()", lambda: "nil"])()

    def items(self, deep):
        return "(" + ",".join(self.value(deep - 1) for _ in range(self.rng.randint(2, 4))) + ")"

    def mixed(self):  # numbers, texts, lists and dicts in one list, for orderby
        r = self.rng
        return "(" + ",".join("(list " + r.choice([self.atom(), self.atom(), self.items(1), f"({self.text()} dict {self.number()})"]) + ")" for _ in range(r.randint(2, 9))) + ")"

    def table(self):
        r = self.rng
        columns = r.sample(["a", "b", "c", "value", "k"], r.randint(1, 3))
        cells = [self.number() if i % 2 == 0 else self.text() for _ in range(r.randint(0, 4)) for i in range(len(columns))]
        return "(insert " + " ".join(columns) + " with " + " ".join(cells) + " end)"

    def value(self, deep):
        r = self.rng
        if deep <= 0:
            return self.atom()
        make = r.randrange(18)
        if make < 3:
            return self.items(deep)
        if make == 3:
            return self.table()
        if make == 4:
            return f"({self.items(deep)} dict {self.items(deep)})"
        if make < 7:
            return "(" + r.choice(ONE) + self.value(deep - 1) + ")"
        if make == 7:
            return "(" + r.choice(ONE) + "@" * r.randint(1, 2) + self.value(deep - 1) + ")"
        if make == 8:
            return self.query(deep)
        if make == 9:
            return f"({self.value(deep - 1)})[{self.value(deep - 2)}]"
        if make == 10:
            return f'("{r.choice(PATTERNS)}" {r.choice(["parse", "format"])} {self.value(deep - 1)})'
        if make == 15:
            return f'("{self.patterns()}" parse "{"".join(r.choice(["x", "a", "b", "c", "12", " ", "-3", "a,b"]) for _ in range(r.randint(0, 4)))}")'
        if make == 11:
            return f"(range {self.small()})" if r.randrange(3) else f"({self.small()} cross {self.table()})"
        if make == 12:
            return f'({self.value(deep - 1)} like "{r.choice(LIKES)}")'
        op = r.choice(TWO)
        left = self.small() if op in SIZED and r.randrange(3) else f"({self.value(deep - 1)})" if op not in SIZED else self.text()
        return f"({left}{op}{self.value(deep - 1)})"

    def patterns(self):  # some patterns in a row, where one after a failure must fail too
        r = self.rng
        taken = lambda: "%" + r.choice(["", "", "-", "2", "3"]) + r.choice(["ra", ".2rab", ".3rabc", "oa", ".2oab", "r,", "o "])
        return "".join(r.choice([taken, taken, lambda: "%i", lambda: "%s", lambda: "%2i", lambda: "x", lambda: "%f", lambda: "%v"])() for _ in range(r.randint(1, 3))) + r.choice(["", "%m", "%m%n", "%z"])

    def query(self, deep):
        r = self.rng
        column = lambda: r.choice(["a", "b", "value", "index", "c", "k", "first value", "count a", "a+1", "gindex", '"x"', "-a", "(b)", "list a", "column", "3", "-2.5", "a.b", "[a]", "(a),b", ".5", "$a", "@a", "first (b)"])
        columns = " ".join((r.choice(["", "", "p:", "q:", '"r s":']) + column()) for _ in range(r.randint(0, 3)))
        clauses = ["", "where " + r.choice(["value", "a", "b>1", "a=b", "index<2", "!index"]), "by " + r.choice(["a", "b", "value", "index%2"]), "orderby " + r.choice(["a", "b", "value", "value", "-index", "list value"]) + r.choice([" asc", " desc"])]
        return f"({r.choice(['select', 'select', 'extract', 'update'])} {columns} {' '.join(r.choice(clauses) for _ in range(r.randint(0, 2)))} from {r.choice([self.table(), self.value(deep - 1), self.mixed()])})"

    def line(self):
        r = self.rng
        name, other = r.choice(NAMES), r.choice(NAMES)
        make = r.randrange(21)
        if make == 0:
            return f"{name}:{self.value(2)}"
        if make == 1:
            return f"{name}[{self.atom()}]:{self.value(1)} show[{name}]"
        if make == 2:
            return f"{name}.{other}:{self.value(1)} show[{name} {name}.{other}]"
        if make == 3:
            return f"show[{name}..{other}]"
        if make == 4:
            return f"show[each v k i in {self.value(2)} (list k),(list v),i end]"
        if make == 5:
            return f"on f x y do if x {self.value(1)} elseif y x else {name}:y end end show[f[{self.value(1)} {self.atom()}] f@{self.value(1)} {name}]"
        if make == 6:
            return f"i:0 while i<{r.randint(0, 4)} i:i+1 {name}:{name},{self.atom()} end show[{name} i]"
        if make == 7:
            return f"local {name}:{self.value(1)} show[{name}[{self.small()}] {name}.a]"
        if make == 8:
            return f'print["{r.choice(PATTERNS)} {r.choice(PATTERNS)}" {self.value(1)} {self.value(1)}]'
        if make == 9:
            return f'show[readcsv["{r.choice(CSV)}"{r.choice(["", " " + chr(34) + "".join(r.choice("sifbLIBTj_") for _ in range(r.randint(0, 4))) + chr(34)])}] writecsv[{self.value(1)}]]'
        if make == 10:
            return f'show[readxml["{r.choice(XML)}"] writexml[readxml["{r.choice(XML)}"] {r.randrange(2)}] writexml[{self.value(1)}]]'
        if make == 11:
            return f"show[eval[{self.text()} ((list {self.text()}) dict list {self.atom()}) {r.randrange(2)}] eval[\"{name}:x+1 x\" (list \"x\") dict list {self.value(1)}]]"
        if make == 12:
            return f"sys.seed:{r.randrange(99)} show[random[{self.value(1)}] random[{self.atom()} {self.small()}] random[] sys.seed]"
        if make == 13:
            return f"show[bits.{r.choice(['and', 'or', 'xor'])}[{self.value(1)} {self.atom()}] bits.decode[{self.small()} {self.value(1)}] bits.encode[{self.small()} {self.value(1)}]]"
        if make == 14:
            outer = r.choice(["", "on g x do x+10 end "])
            return f"{outer}on h do {r.choice(['', f'local {name}:{self.atom()}', 'on g x do x*3 end'])} send {r.choice(['g', 'g', name])}[{self.small()}] end show[h[] send {r.choice(['g', 'h', name])}[{self.small()}]]"
        if make == 15:  # An exact root shows a wrong last bit in its floor. The answers stay small, since macOS's own pow misses the last bit of 1 in some 400, and a large number shows it
            return f"show[floor {r.choice(['1', '1000'])}*({r.choice(['(range 30)^3', '(range 9)+0.5', self.number()])})^({r.choice(['1/3', '2/3', '-2/3', '0.5', '1.5', '-0.1', '-3', '2'])})]"
        return f"show[{self.value(3)}]"

    def program(self):
        text = "a:1 b:\"text\" c:3,4,5 k:(\"a\",\"b\") dict 1,2\n" + "\n".join(self.line() for _ in range(12)) + "\n"
        if self.rng.randrange(6) == 0:  # a text may end inside a string
            text += self.rng.choice(['show["', 'show["abc', f'{self.rng.choice(NAMES)}:"', '"a\\n', 'show[eval["\\""]]'])
        # one of four has a piece taken out, put in or moved, and then its error must be the same one. It ends before it runs, since it could go on for ever
        if self.rng.randrange(4) == 0:
            parts = re.findall(r"\w+|\s+|.", text)
            at = self.rng.randrange(len(parts))
            parts[at : at + self.rng.randrange(2)] = [self.rng.choice([*parts, *ODD])]
            text = "exit[0]\n" + "".join(parts)
        return text


with tempfile.TemporaryDirectory() as scratch:
    decker, LILT = scratch + "/decker", scratch + "/decker/c/build/lilt"
    shutil.copytree(sys.argv[1], decker, ignore=shutil.ignore_patterns(".git", "build"))
    os.makedirs(decker + "/c/build", exist_ok=True)
    with open(decker + "/c/lilt.c", encoding="utf-8") as f:
        text = f.read()
    with open(decker + "/c/lilt.c", "w", encoding="utf-8") as f:
        f.write(SORT + text)
    made = subprocess.run(["make", "lilt"], cwd=decker, capture_output=True, timeout=300)
    if made.returncode:
        sys.exit("decker-refs: make lilt failed: " + made.stderr.decode("latin-1")[-2000:])
    # a deck's module is a script, so a test that takes one from a deck gets its script instead
    def module(m):
        with open(f"{decker}/{m[1]}", encoding="utf-8") as f:
            deck = f.read()
        script = re.search(r"\{module:" + m[2] + r"\}.*?\{script(?::\w*)?\}\n(.*?)\n\{end\}", deck, re.S)
        if not script:
            sys.exit(f"decker-refs: found no script of the module {m[2]} in {m[1]}")
        with open(f"{decker}/{m[2]}.lil", "w", encoding="utf-8") as f:
            f.write(script[1])
        return f'eval[read["{m[2]}.lil"]].vars.module'
    names = sorted(os.listdir(decker + "/tests"))
    tests = [f"tests/{n}" for n in names if n.endswith(".lil") and n not in NEEDS_DECKS] + ["tests/puzzles/top10.lil", "tests/puzzles/weeklychallenge.lil"]
    for test in tests:
        with open(f"{decker}/{test}", encoding="utf-8") as f:
            text = re.sub(r'import\["(examples/decks/\w+\.deck)"\]\.(\w+)', module, f.read())
        # a puzzle goes as a whole, and elsewhere a line stands alone
        parts = re.split(r"(?m)^(?=problem\[)", text) if "puzzles" in test else text.splitlines(True)
        with open(f"{decker}/{test}", "w", encoding="utf-8") as f:
            f.write("".join(part for part in parts if not NEEDS_DECKS_PART.search(part)))
        compare(f"{test} on slap-asan", test, decker, "slap-asan")
        took = compare(test, test, decker)
        if took[1] > 1:
            print(f"{test} takes {took[0]:.2f} s in C and {took[1]:.2f} s in slap")
    for name, what in NEEDS_DECKS.items():
        print(f"{name} is not run, since it needs {what}")
    for i in range(PROGRAMS):
        with open(decker + "/random.lil", "w") as f:
            f.write(Maker(random.Random(f"{SEED} {i}")).program())
        before = bad
        compare(f"random program {i} of seed {SEED}", "random.lil", decker)
        if bad > before and len(sys.argv) > 4:
            shutil.copy(decker + "/random.lil", f"{sys.argv[4]}/{SEED}-{i}.lil")
print(f"decker-refs: {len(tests)} tests and {PROGRAMS} random programs, {bad} differ, and {lost} broke lilt itself")
if lost > 3 + PROGRAMS // 20:  # normal is 1 of 120
    sys.exit(f"decker-refs: lilt broke on {lost} of {len(tests)} tests and {PROGRAMS} random programs, and this expects at most {3 + PROGRAMS // 20}. So they say too little. Look at what class Maker makes, or at how lilt was built")
sys.exit(bool(bad))
