#!/usr/bin/env python3
"""Compares examples/lib/lil.slap and examples/lib/deck.slap with lilt, Decker's own Lil in C, output for output.
Not part of make test, since it needs Decker's source.

    python3 tests/decker-refs.py path/to/decker [programs] [seed]

It builds lilt in a scratch directory. Then it runs on both: Decker's tests, and random programs, each of which shows some
values. What a test does with an image, a sound, an array or rich text is left out, since those come with the decks.
Then both read and write decks: each one in Decker's source, and as many random ones as programs, which are made up or are one of Decker's with pieces
of it changed."""

import base64, os, random, re, shutil, subprocess, sys, tempfile, time

os.chdir(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
if len(sys.argv) < 2 or not os.path.isfile(sys.argv[1] + "/c/lilt.c"):
    sys.exit("decker-refs: expected the path of Decker's source folder, with a c/lilt.c in it, got " + repr(sys.argv[1:2]))
PROGRAMS = int(sys.argv[2]) if len(sys.argv) > 2 else 300
SEED = int(sys.argv[3]) if len(sys.argv) > 3 else 1
NEEDS_DECKS = {"rtext.lil": "rtext and image"}  # whole tests of an interface that lil.slap does not have
NEEDS_DECKS_PART = re.compile(r"\b(image|sound|array)\[|\brtext\.|\b(img|snd)\[|%%IMG")
bad = lost = refused = 0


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


# Reads each deck of its arguments and writes it beside the first, or says why not
DECK_PROGRAM = """"./examples/lib/deck.slap" import
args (=path deck-new (path read (fail) else deck-read {'ok (drop deck-write =text path ".slap" cat text) 'no (=why path ".no" cat why)} case write (fail) else drop) build drop) each
"""
# NOTE: A random deck runs on a lilt with ASan. Alternative: the plain one. It reads past the end of its memory where a value has the wrong type or a block is cut short,
# and what it writes then is chance. With ASan it stops there, and that deck counts as one that broke lilt.
NUMBERS = ["0", "1", "-1", "2", "3", "7.5", "0.25", "-3.75", "-40", "99", "250", "300", "5000", "70000", "0.05", "1e3", "-0", "12.3456789", "33", "31"]
TEXTS = ["", "a", "abc", "two words", "12", "-3.5", "none", "solid", "invert", "transparent", "plain", "code", "rich", "center", "right", "rect", "check", "invisible", "vert", "bar", "compact", "horiz",
         "body", "menu", "mono", "tiny", "field", "button", "slider", "grid", "canvas", "contraption", "card", "big", "small", "%05.2f", "sbi", "{l}x{r}", "a:b", "</b>", "é“x”", "☃", "\\n\\\"", "on click do\\n go[1]\\nend", "A"]
FIELDS = ["name", "type", "size", "pos", "locked", "animated", "volatile", "script", "font", "pattern", "show", "text", "style", "value", "shortcut", "border", "scrollbar", "align", "scroll", "interval", "step",
          "format", "headers", "lines", "bycell", "widths", "row", "col", "image", "draggable", "brush", "scale", "clip", "def", "widgets"]
TYPICAL = {"type": ["button", "field", "slider", "grid", "canvas", "contraption"], "show": ["solid", "invert", "transparent", "none"], "font": ["body", "menu", "mono", "tiny"], "def": ["big", "small"],
           "style": ["rect", "check", "invisible", "round", "plain", "code", "rich", "vert", "bar", "compact", "horiz"], "align": ["left", "center", "right"]}
PAIRS = {"size", "pos", "interval"}


class Decks:
    def __init__(self, rng, decks):
        self.rng, self.decks = rng, decks

    def number(self):
        return self.rng.choice(NUMBERS)

    def text(self):
        return '"' + self.rng.choice(TEXTS) + '"'

    def list(self, n):
        return "[" + ",".join(self.number() for _ in range(n)) + "]"

    def block(self):
        r = self.rng
        kind = r.choice(["IMG0", "IMG1", "IMG2", "IMG3", "IMG3", "SND0", "SND1", "DAT0", "DAT3", "DAT7", "DATa", "IMG9", "ZZZ0", "img2"])
        w, h = r.choice([(0, 0), (1, 1), (8, 2), (9, 3), (5, 7), (16, 16), (3, 0), (20, 9)])
        head = bytes([0, w, 0, h]) if "IMG" in kind.upper() else b""
        n = w * h
        if kind == "IMG3":  # codes of the smallest size, most of them for plain pixels, and now and then a new code or a clear
            bits, width, body, count = 4, 3, bytearray(), 1
            codes, held = [r.choice([0, 1, 0, 1, 2, 3, 4, 6, 7, 5]) for _ in range(n)], 3
            for c in codes:
                bits |= c << held
                held += width
            body = (bits >> 0).to_bytes(held // 8 + 1, "little")
            body = bytes([2]) + body
        else:
            body = bytes(r.choice([0, 1, 1, 2, 7, 33, 255, r.randrange(256)]) for _ in range(max(0, r.choice([n, n, n * 2, (w + 7) // 8 * h, n // 2, 3]))))
        text = base64.b64encode(head + body).decode()
        if r.randrange(5) == 0 and text:
            at = r.randrange(len(text))
            text = text[:at] + r.choice(["", "=", "A", "/", "zz", "-"]) + text[at + r.randrange(3) :]
        return "%%" + kind + text

    def odd(self, deep=2):
        r = self.rng
        make = r.randrange(14)
        if make < 3:
            return self.number()
        if make < 6:
            return self.text()
        if make == 6:
            return r.choice(["null", "true", "false", "", "nope", "[", '"open', "%%", "{}", "[]", "<>"])
        if make == 7:
            return '"' + self.block() + '"'
        if make == 8:
            return self.block()
        if deep and make < 11:
            return "[" + ",".join(self.odd(deep - 1) for _ in range(r.randint(0, 4))) + "]"
        if deep and make == 11:
            return "{" + ",".join((self.text() if r.randrange(4) else self.number()) + ":" + self.odd(deep - 1) for _ in range(r.randint(0, 3))) + "}"
        if deep and make == 12:
            return "<" + ",".join(self.text() + ":[" + ",".join(self.odd(0) for _ in range(r.randint(0, 3))) + "]" for _ in range(r.randint(0, 3))) + ">"
        return self.list(r.randint(1, 5))

    def column(self, make, n):
        return "[" + ",".join(make() for _ in range(n)) + "]"

    def rich(self):
        r = self.rng
        n = r.randint(0, 3)
        parts = ['"text":' + self.column(self.text, n), '"font":' + self.column(lambda: r.choice(['""', '"menu"', "3"]), n),
                 '"arg":' + self.column(lambda: r.choice(['""', '""', '"go"', '"' + self.block() + '"']), n), '"pat":' + self.column(lambda: r.choice(["1", "1", "32", "300", '"1"']), n), '"more":[1]']
        r.shuffle(parts)
        return "{" + ",".join(parts[: r.choice([5, 4, 4, 3, 2])]) + "}"

    def table(self):
        r = self.rng
        n = r.randint(0, 3)
        return "{" + ",".join(f'"{k}":' + self.column(lambda: r.choice([self.number, self.text, self.number, self.block])(), n) for k in r.sample(["a", "b", "c c", "_hideby"], r.randint(0, 3))) + "}"

    def value(self, key, kind):
        r = self.rng
        if r.randrange(9) == 0:
            return self.odd()
        if key in TYPICAL:
            return '"' + r.choice(TYPICAL[key]) + '"'
        if key in PAIRS:
            return self.list(2) if r.randrange(8) else self.list(r.randint(0, 3))
        if key == "image":
            return '"' + self.block() + '"'
        if key == "value":
            return {"field": r.choice([self.text, self.rich, self.rich]), "grid": self.table}.get(kind, self.number)()
        if key == "clip":
            return self.list(4)
        if key == "widths":
            return self.list(r.randint(0, 4))
        if key == "scale":
            return r.choice(["0.05", "0.5", "1", "2", "3.3", "7", "0.1"])
        if key == "widgets":
            return "{" + ",".join(f'"{n}":' + self.widget(None) for n in r.sample(["a", "b", "c", "b1"], r.randint(0, 3))) + "}"
        if key in ("script", "text", "format", "shortcut", "name"):
            return self.text()
        return self.number()

    def widget(self, kind):
        r = self.rng
        keys = r.sample(FIELDS[2:], r.randint(0, 12))
        if kind and r.randrange(3):
            keys = [k for k in keys if k != "widgets" or kind == "contraption"]
        parts = [f'"{k}":{self.value(k, kind)}' for k in keys]
        if kind:
            parts += [f'"type":"{kind}"'] + (['"def":"' + r.choice(TYPICAL["def"]) + '"'] if kind == "contraption" else [])
            r.shuffle(parts)
        return "{" + ",".join(parts) + "}"

    def widgets(self, inside):
        r = self.rng
        kinds = TYPICAL["type"][: 5 if inside and r.randrange(6) else 6]
        return "{widgets}\n" + "".join(f"{n}:{self.widget(r.choice(kinds))}\n" for n in [r.choice(["a", "b", "c", "b1", "button1", "a{c}b", "", "x y"]) for _ in range(r.randint(0, 5))])

    def part(self):
        r = self.rng
        make = r.randrange(9)
        name = r.choice(["home", "card1", "big", "small", "", "x{r}", "home"])
        lines = lambda keys: "".join(f"{k}:{self.value(k, None)}\n" for k in r.sample(keys, r.randint(0, len(keys))))
        if make == 0:
            return "{fonts}\n" + "".join(f'{r.choice(["tiny", "body", "other"])}:"%%FNT{r.randrange(3)}' + base64.b64encode(bytes([r.choice([0, 3, 8, 9]), r.choice([0, 1, 2]), 1]) + bytes(r.randrange(256) for _ in range(r.randrange(40)))).decode() + '"\n' for _ in range(2))
        if make == 1:
            return "{sounds}\n" + "".join(f'{r.choice(["ping", "pong"])}:{r.choice([self.odd(1), chr(34) + "%%SND0AAECAwQF" + chr(34)])}\n' for _ in range(2)).replace(":[", ":1 [")
        if make < 5:
            return f"{{card:{name}}}\n" + lines(["name", "image", "script", "other"]) + self.widgets(False)
        if make == 5:
            return f"{{module:{name}}}\n" + lines(["name", "description", "version"]) + "{data}\n" + "".join(f"{k}:{self.odd()}\n" for k in r.sample(["a", "b", "{l}", "a b"], r.randint(0, 3))) + "{script}\nmod:1 a/b <{s}x\n{end}\n"
        if make == 6:
            return "{script:" + r.choice(["home.0", "abc", "0", "x y"]) + "}\non click do\n {l} # {r}\nend\n{end}\n"
        if make == 7:
            return r.choice(["# a note\n", "\n\n", "garbage\n", "{deck}\n" + lines(["name", "author", "size"]), "{nothing}\n", "{widgets}\n"])
        return self.prototype(name)

    def prototype(self, name):
        r = self.rng
        lines = [f"{k}:{self.value(k, None)}\n" for k in r.sample(["name", "image", "script", "description", "version", "template"], r.randint(0, 2))]
        lines += [f"size:{self.list(2)}\n"] * r.randrange(2) + [f"margin:{self.list(4)}\n"] * r.randrange(2) + [f"resizable:{r.randrange(2)}\n"] * r.randrange(2)
        if r.randrange(3) == 0:
            lines.append("attributes:{" + ",".join(f'"{k}":["a",{self.text()},{self.number()}]' for k in r.sample(["name", "label"], r.randint(1, 2))) + ',"type":["bool","nope","rich"]}\n')
        r.shuffle(lines)
        return f"{{contraption:{name}}}\n" + "".join(lines) + self.widgets(True)

    def made(self):
        r = self.rng
        keys = ["card", "size", "esize", "locked", "script", "name", "author", "corners", "patterns", "animations", "version", "other"]
        special = {"esize": lambda: self.list(2), "patterns": lambda: '"' + self.block() + '"', "animations": lambda: "[" + ",".join(self.list(r.randint(0, 4)) for _ in range(r.randint(0, 5))) + "]"}
        head = "".join(f"{k}:{special.get(k, lambda: self.value(k, None))()}\n" for k in r.sample(keys, r.randint(0, 8)))
        return "{deck}\n" + head + self.prototype("big") * r.randrange(2) + self.prototype("small") * r.randrange(2) + "".join(self.part() for _ in range(r.randint(0, 7)))

    def changed(self):
        r = self.rng
        # lilt runs a module's script when it reads a deck, and deck.slap does not: no changed script may store to the deck's data
        lines = re.sub(r"\bdata(?=[.\[])", "date", r.choice(self.decks)).split("\n")
        for _ in range(r.randint(1, 8)):
            at = r.randrange(len(lines))
            line = lines[at]
            make = r.randrange(7)
            if make == 0:
                del lines[at : at + r.randint(1, 3)]
            elif make == 1:
                lines.insert(r.randrange(len(lines)), line)
            elif make == 2 and lines:
                other = r.randrange(len(lines))
                lines[at], lines[other] = lines[other], line
            elif make == 3 and line:
                i = r.randrange(len(line))
                lines[at] = line[:i] + r.choice(["", "{", "}", ":", '"', ",", "0", "A", "%%", "</script>"]) + line[i + r.randrange(3) :]
            else:  # another value for one of its keys
                found = list(re.finditer(r'"(\w+)":("[^"]*"|-?[\d.]+|\[[^\[\]]*\])', line))
                if found:
                    m = r.choice(found)
                    lines[at] = line[: m.start(2)] + self.value(m[1], None) + line[m.end(2) :]
            lines = lines or [""]
        return "\n".join(lines)


def decks(paths, lilt, lilt_cwd, names):
    """Reads and writes each deck on both. lilt's own failures count as lost, but slap must get through those decks too."""
    global bad, lost, refused
    for path in paths:
        for end in (".slap", ".no", ".lilt"):
            if os.path.exists(path + end):
                os.remove(path + end)
    done = 0
    while done < len(paths):  # a deck that stops slap is counted, and the next run goes on behind it
        r = subprocess.run([os.path.abspath("slap"), *paths[done:]], input=DECK_PROGRAM.encode(), capture_output=True, timeout=60 + len(paths))
        while done < len(paths) and (os.path.exists(paths[done] + ".slap") or os.path.exists(paths[done] + ".no")):
            done += 1
        if r.returncode:
            bad += 1
            print(f"{names[done]}: slap stops\n  {r.stderr.decode()[:400]}")
            if len(sys.argv) > 4:
                shutil.copy(paths[done], sys.argv[4])
            done += 1
    for path, name in zip(paths, names):
        with open(path + ".lil", "w") as f:
            f.write(f'write["{path}.lilt" newdeck[read["{path}" "text"]]]' if not path.endswith(".deck") else f'write["{path}.lilt" read["{path}"]]')
        try:
            r = subprocess.run([lilt, path + ".lil"], capture_output=True, timeout=20, cwd=lilt_cwd, env={**os.environ, "ASAN_OPTIONS": "detect_leaks=0:allocator_may_return_null=1"})
        except subprocess.TimeoutExpired:
            r = None
        if r is None or r.returncode or not os.path.exists(path + ".lilt"):
            lost += 1
            continue
        with open(path + ".lilt", "rb") as f:
            want = f.read()
        got = b""
        if os.path.exists(path + ".no"):  # it says so of no deck but one with more pixels than it takes
            with open(path + ".no", encoding="utf-8") as f:
                got = f.read().encode()
            if b"pixels at most" in got:
                if name == path:  # one of Decker's own, which are all small enough
                    bad += 1
                    print(f"{name}: deck.slap refuses it: {got.decode()}")
                else:
                    refused += 1
                continue
        if os.path.exists(path + ".slap"):
            with open(path + ".slap", "rb") as f:
                got = f.read()
        if got != want:
            bad += 1
            at = next((i for i, (x, y) in enumerate(zip(want, got)) if x != y), min(len(want), len(got)))
            print(f"{name}: differs from byte {at} on\n  C    {want[max(0, at - 60) : at + 60]}\n  slap {got[max(0, at - 60) : at + 60]}")
            if len(sys.argv) > 4:
                shutil.copy(path, f"{sys.argv[4]}/{os.path.basename(path)}")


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
    own = sorted(f"{decker}/{d}/{n}" for d in ("examples/decks", "tests/dom") for n in os.listdir(f"{decker}/{d}") if n.endswith((".deck", ".deck.html")))
    decks(own, LILT, decker, own)
    checked = subprocess.run(["cc", "-O1", "-w", "-fsanitize=address", "-o", LILT + "-asan", "c/lilt.c", '-DVERSION="0"', "-lm"], cwd=decker, capture_output=True, timeout=300)
    if checked.returncode:
        sys.exit("decker-refs: lilt with ASan does not build: " + checked.stderr.decode("latin-1")[-2000:])
    small = []
    for path in own:
        if os.path.getsize(path) < 40000:
            with open(path, encoding="utf-8") as f:
                small.append(f.read())
    for first in range(0, PROGRAMS, 50):
        paths, names = [], []
        for i in range(first, min(first + 50, PROGRAMS)):
            rng = random.Random(f"deck {SEED} {i}")
            maker = Decks(rng, small)
            paths.append(f"{scratch}/{SEED}-{i}.deck")
            names.append(f"random deck {i} of seed {SEED}")
            with open(paths[-1], "w", encoding="utf-8") as f:
                f.write(maker.changed() if rng.randrange(3) == 0 else maker.made())
        decks(paths, LILT + "-asan", decker, names)
print(f"decker-refs: {len(tests)} tests, {PROGRAMS} random programs, {len(own)} decks and {PROGRAMS} random decks, {bad} differ, {refused} have more pixels than deck.slap takes, and {lost} broke lilt itself")
if lost > 3 + PROGRAMS // 20:  # normal is 1 of 120
    sys.exit(f"decker-refs: lilt broke on {lost} of {len(tests)} tests and {PROGRAMS} random programs and decks, and this expects at most {3 + PROGRAMS // 20}. So they say too little. Look at what class Maker and class Decks make, or at how lilt was built")
if refused > 3 + PROGRAMS // 100:  # normal is 1 of 1200
    sys.exit(f"decker-refs: deck.slap refused {refused} of {PROGRAMS} random decks for their pixels, and this expects at most {3 + PROGRAMS // 100}. Look at DK-ROOM, or at what class Decks makes")
sys.exit(bool(bad))
