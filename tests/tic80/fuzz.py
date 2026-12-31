#!/usr/bin/env python3
"""Random tic80 carts, run in lua.slap and in TIC-80's core on pc (build.sh
builds the dumper there). It prints every cart whose screen or trace differs.
Not part of make test, since it needs pc.

    python3 tests/tic80/fuzz.py [carts] [seed]

A cart draws 30 shapes a frame for 2 frames, with corners inside the screen, on
its edges and far off it. Half of the shapes are text, sprites and maps, from
random tiles, map rows and palettes at the cart's end. A third of the lines
trace arithmetic and calls of Lua's library instead. What C's libm gives is
compared to 12 digits, since C does not say how it rounds. The carts stay in the
scratch directory that it names."""

import concurrent.futures, io, itertools, os, random, subprocess, sys, tarfile, tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import harness

N = int(sys.argv[1]) if len(sys.argv) > 1 else 40
SEED = int(sys.argv[2]) if len(sys.argv) > 2 else 1
PC = "pc"
W, H, FRAMES = 240, 136, 2


def whole(rng):
    return rng.choice([rng.randrange(-30, 270), rng.randrange(0, 136), rng.choice([-1000, -241, -1, 0, 1, 135, 136, 239, 240, 1000])])


def coord(rng):
    return whole(rng) + rng.choice([0, 0, 0, 0.25, 0.5, 0.75])


def size(rng):
    return rng.choice([rng.randrange(-4, 60), rng.randrange(0, 12), 300])


def text(rng):
    n = rng.randrange(0, 14)
    return '"' + "".join(rng.choice(["\\n", "\\127", "\\200", "\\0", " ", "  "] + [chr(c) for c in range(33, 127) if chr(c) not in '"\\'] * 2) for _ in range(n)) + '"'


def clear(rng):
    return rng.choice(["-1", "0", str(rng.randrange(0, 18)), "{" + ", ".join(str(rng.randrange(0, 18)) for _ in range(rng.randrange(0, 5))) + "}", "{1, nil, 2}"])


def data(rng):
    """The sections at a cart's end."""
    row = lambda n, digits="0123456789abcdef": "".join(rng.choice(digits) for _ in range(n))
    few = lambda: "".join(rng.sample("0123456789abcdef", 3))
    out = ""
    for name, count, width, rows in (("TILES", 256, 64, 40), ("SPRITES", 256, 64, 20), ("MAP", 136, 480, 60), ("PALETTE", 1, 96, 1)):
        if rng.random() < 0.8:
            picked = sorted({rng.choice([rng.randrange(count), rng.randrange(min(count, 20))]) for _ in range(rows)})
            out += f"-- <{name}>\n" + "".join(f"-- {r:03}:{row(width, few()) if width == 64 else row(width)}\n" for r in picked) + f"-- </{name}>\n\n"
    return out


def cell(rng):
    return f"{rng.choice([rng.randrange(0, 40), rng.randrange(-300, 500)])}, {rng.choice([rng.randrange(0, 20), rng.randrange(-200, 300)])}"


def cart_call(rng):
    """A call of a word that reads the font or the cart's data, with some of its last arguments left out."""
    scale = rng.choice([1, 1, 1, 2, 3, 0, -1, 7])
    args = lambda first, *groups: ", ".join([first] + list(groups[: rng.randrange(0, len(groups) + 1)]))
    at = f"{coord(rng)}, {coord(rng)}"
    return rng.choice(
        [
            lambda: f"trace(print({args(text(rng), at, str(rng.randrange(-20, 34)), rng.choice(['true', 'false']), str(scale), rng.choice(['true', 'false']))}))",
            lambda: f"spr({args(str(rng.randrange(-2, 600)), at, clear(rng), str(scale), str(rng.randrange(0, 6)), str(rng.randrange(0, 6)), f'{rng.randrange(-1, 5)}, {rng.randrange(-1, 5)}')})",
            lambda: f"map({args(cell(rng), f'{rng.randrange(-1, 34)}, {rng.randrange(-1, 20)}', at, clear(rng), str(scale))})",
            lambda: f"map({cell(rng)}, {rng.randrange(0, 12)}, {rng.randrange(0, 9)}, {at}, {clear(rng)}, {scale}, function(tile, x, y) return tile + {rng.randrange(0, 300)}, x % 4, y % 4 end)",
            lambda: f"mset({cell(rng)}, {rng.randrange(-5, 600)})",
            lambda: f"trace(mget({cell(rng)}))",
        ]
    )()


def pick(rng, *makers):
    return rng.choice(makers)()


def literal(rng):
    """A number, or a text that reads as one."""
    return pick(
        rng,
        lambda: str(rng.randrange(-9, 10)),
        lambda: str(rng.randrange(-9, 10)),
        lambda: str(rng.choice([1, -1]) * rng.randrange(1 << rng.randrange(1, 64))),
        lambda: hex(rng.randrange(1 << rng.randrange(1, 70))),
        lambda: rng.choice(["math.maxinteger", "math.mininteger", "math.huge", "-math.huge", "(0/0)", "-0.0", "0.0", "math.pi", "2^53", "1e15", "9223372036854775808", "0x.8p1", "0xA.8", "5e-324", "1.7976931348623157e308"]),
        lambda: repr(rng.uniform(-10, 10)),
        lambda: f"{rng.uniform(-100, 100):.{rng.randrange(0, 4)}f}",
        lambda: f"{rng.randrange(-99, 99)}e{rng.randrange(-30, 30)}",
        lambda: f"{rng.randrange(-40, 40) / 4}",
        lambda: f'"{rng.choice(["", " "])}{rng.choice([rng.randrange(-99, 99), rng.randrange(-99, 99) / 8, hex(rng.randrange(99)), "1e2"])}{rng.choice(["", " "])}"',
    )


def number(rng, depth=3):
    """An expression that C rounds in one way only, and that never fails."""
    if depth == 0 or rng.random() < 0.15:
        return "(" + literal(rng) + ")"
    e = lambda: number(rng, depth - 1)
    n = lambda: f"({e()} + 0)"
    not_zero = lambda: rng.choice(["3", "-3", "7", "-1", "2.5", "-0.75", "1e10", "math.huge", "-math.huge", "0.0", "math.mininteger", "math.maxinteger", str(rng.randrange(1, 1000))])
    return pick(
        rng,
        lambda: f"({e()} {rng.choice(['+', '-', '*', '/'])} {e()})",
        lambda: f"({e()} {rng.choice(['+', '-', '*', '/'])} {e()})",
        lambda: f"({e()} {rng.choice(['//', '%'])} {not_zero()})",
        lambda: f"(-{e()})",
        lambda: f"({n()} {rng.choice(['<', '<=', '>', '>=', '==', '~='])} {n()} and {e()} or {e()})",
        lambda: whole_number(rng, depth - 1),
        lambda: f"math.{rng.choice(['floor', 'ceil', 'abs', 'sqrt', 'deg', 'rad'])}({e()})",
        lambda: f"math.{rng.choice(['max', 'min'])}({n()}, {n()}, {n()})",
        lambda: f"math.fmod({e()}, {not_zero()})",
        lambda: f"(math.tointeger({e()}) or {e()})",
        lambda: f"({e()} ^ {rng.choice(['2', '0.5', '0', '1', '-1'])})",
    )


def whole_number(rng, depth=2):
    if depth <= 0:
        return rng.choice([f"({rng.randrange(-99, 99)})", hex(rng.randrange(1 << 64)), f"{rng.randrange(99)}.0", '"0x1F"', '"12"', "math.mininteger", str(rng.randrange(1 << 62))])
    e = lambda: whole_number(rng, depth - 1)
    return pick(rng, lambda: f"({e()} {rng.choice(['&', '|', '~', '<<', '>>'])} {e()})", lambda: f"({e()} {rng.choice(['<<', '>>'])} ({rng.randrange(-70, 70)}))", lambda: f"(~{e()})")


def libm(rng):
    x = rng.choice([rng.uniform(-7, 7), rng.uniform(-1, 1), rng.uniform(-1000, 1000), rng.randrange(-20, 20), rng.uniform(0, 1e6), 0.0, -0.0])
    y = rng.choice([rng.uniform(-5, 5), rng.randrange(-20, 20), rng.uniform(0, 100)])
    return pick(
        rng,
        lambda: f"math.{rng.choice(['sin', 'cos', 'tan'])}({x})",
        lambda: f"math.{rng.choice(['asin', 'acos'])}({rng.choice([rng.uniform(-1, 1), 1, -1, 0, 0.5])})",
        lambda: f"math.atan({x}, {y})",
        lambda: f"math.atan({x})",
        lambda: f"math.exp({y})",
        lambda: f"math.log({abs(x)}{rng.choice(['', ', 2', ', 10', ', 3', ', 0.5'])})",
        lambda: f"math.log({rng.choice([2, 10, 5])}^{rng.randrange(-20, 20)}, {rng.choice([2, 10])})",
        lambda: f"(({abs(x)}) ^ ({y}))",
        lambda: f"(({x}) ^ ({rng.randrange(-9, 12)}))",
    )


def word(rng, letters="ab1 .-%A_x,", most=12):
    return '"' + "".join(rng.choice(letters) for _ in range(rng.randrange(0, most))) + rng.choice(["", "", "\\n", "\\0b"]) + '"'


def pattern(rng):
    """A pattern that is well formed, and how many captures it has."""
    one = lambda: rng.choice(["a", "b", "1", " ", ".", "%.", "%%", "%a", "%d", "%s", "%w", "%p", "%z", "%Z", "%A", "%D", "%S", "%W", "%l", "%u", "%c", "%x", "[ab]", "[^ab]", "[a-c1]", "[%d.]", "[^%s]", "[]a]", "[a-]", "%-"])
    item = lambda: one() + rng.choice(["", "", "", "*", "+", "-", "?"])
    out, caps = rng.choice(["", "", "", "^"]), 0
    for _ in range(rng.randrange(1, 4)):
        kind = rng.randrange(10)
        if kind < 2:
            out, caps = out + "(" + item() + rng.choice(["", item()]) + ")", caps + 1
        elif kind == 2:
            out, caps = out + "()", caps + 1
        elif kind == 3:
            out += rng.choice(["%f[%w]", "%f[%W]", "%b1a", "%bab", "%f[^a]", "%f[%z]", "%f[%Z]"])
        elif kind == 4 and "(" in out and "()" not in out:
            out += "%" + str(rng.randrange(1, caps + 1))
        else:
            out += item()
    return '"' + out + rng.choice(["", "", "", "$"]) + '"', caps


def form(rng):
    """string.format with one argument that suits its letter."""
    flags = "".join(rng.sample("-+ #0", rng.choice([0, 0, 1, 2])))
    width, precise = rng.choice(["", "", str(rng.randrange(1, 25))]), rng.choice(["", "", f".{rng.randrange(0, 20)}", "."])
    letter = rng.choice("ddixXocsqeEfgGgfu")
    if letter in "dixXou":
        return f'string.format("<%{flags}{width}{precise}{letter}>", {whole_number(rng, 1)})'
    if letter in "eEfgG":
        return f'string.format("<%{flags}{width}{precise}{letter}>", {number(rng, 1)})'
    left = "-" if "-" in flags else ""
    if letter == "c":
        return f'string.format("<%{left}{width}c>", {rng.randrange(32, 127)})'
    if letter == "q":
        return f'string.format("%q", {rng.choice([word(rng), str(rng.randrange(-99, 99)), "nil", "true"])})'
    text = rng.choice(['"abcdef"', "12", "1.5", "nil", "true"])
    return f'string.format("<%{left}{width}{precise}s|%%>", {text})'


def texts(rng):
    s, (p, caps) = word(rng), pattern(rng)
    place = lambda: str(rng.randrange(-8, 14))
    more = lambda: rng.choice(["", ", " + place()])
    fill = '"' + "".join(rng.choice(["x", "<", "%0", "%%"] + [f"%{k + 1}" for k in range(max(caps, 1))]) for _ in range(rng.randrange(0, 4))) + '"'
    most = rng.choice(["", f", {rng.randrange(-1, 5)}", f", {rng.randrange(0, 5)}.0", f', "{rng.randrange(0, 5)}"'])
    digits = "".join(rng.choice(["1", "9", "0", ".", "e", "-", "+", "x", "f", " ", "0x", "p", "17", "5e", "e2", "9223372036854775807"]) for _ in range(rng.randrange(0, 5)))
    based = "".join(rng.choice("-  01279azAZ") for _ in range(rng.randrange(0, 5)))
    return pick(
        rng,
        lambda: f"string.find({s}, {p}{more()})",
        lambda: f"string.find({s}, {word(rng, 'ab.', 3)}, {place()}, {rng.choice(['true', 'false'])})",
        lambda: f"string.match({s}, {p}{more()})",
        lambda: f"string.gsub({s}, {p}, {fill}{most})",
        lambda: f"string.gsub({s}, {p}, function(a, b) return {rng.choice(['a', 'b', 'nil', 'type(a) .. tostring(b)', '#tostring(a)', 'false'])} end)",
        lambda: f"string.gsub({s}, {p}, {{a = 'X', b = 1.5, [1] = 'one', ['1'] = false}})",
        lambda: f"(function() local out, n = '', 0 for a, b in string.gmatch({s}, {p}) do n = n + 1 out = out .. tostring(a) .. '/' .. tostring(b) .. ';' end return out, n end)()",
        lambda: f"string.byte({s}{rng.choice([more(), ', ' + place() + ', ' + place()])})",
        lambda: f"string.sub({s}, {place()}{more()})",
        lambda: f"({s}):rep({rng.randrange(-1, 4)}{rng.choice(['', ', 1.5'])})",
        lambda: f"({s}):{rng.choice(['upper', 'lower', 'reverse', 'len'])}()",
        lambda: f"string.char({', '.join(str(rng.randrange(33, 127)) for _ in range(rng.randrange(0, 5)))})",
        lambda: f'tonumber("{digits}")',
        lambda: f'tonumber("{based}", {rng.choice([2, 8, 10, 16, 36])})',
        lambda: f"{rng.randrange(99)} .. {number(rng, 1)}",
        lambda: form(rng),
        lambda: form(rng),
        lambda: form(rng),
    )


def tables(rng):
    n = rng.randrange(0, 12)
    t = "{" + ", ".join(str(rng.choice([rng.randrange(0, 9), rng.randrange(0, 9) / 2])) for _ in range(n)) + "}"
    step = rng.choice([1, 2, -1, -2, 0.5, 0.1, -0.25, 1.0])
    bounds = [str(rng.choice([rng.randrange(-5, 9), rng.randrange(-20, 30) / 4])) for _ in range(2)]
    return pick(
        rng,
        lambda: f"(function() local t = {t} table.sort(t{rng.choice(['', ', function(a, b) return a > b end'])}) return table.concat(t, ' ') end)()",
        # equal elements land where the reference's quicksort leaves them
        lambda: f"(function() local t = {{}} for i = 1, {rng.randrange(1, 90)} do t[i] = {{i * {rng.randrange(1, 99)} % {rng.randrange(2, 9)}, i}} end table.sort(t, function(a, b) return a[1] < b[1] end) local out = '' for i = 1, #t do out = out .. t[i][2] .. ' ' end return out end)()",
        lambda: f"(function() local t = {t} table.insert(t, {rng.randrange(1, n + 2)}, 'new') table.insert(t, 7.0) return table.remove(t, {rng.randrange(1, n + 3)}), table.remove(t), table.concat(t, ',') end)()",
        lambda: f"table.concat({t}, {word(rng, 'ab', 3)}, {rng.randrange(1, 4)}, {rng.randrange(0, n + 1)})",
        lambda: f"table.unpack({t}, {rng.randrange(-1, 4)}, {rng.randrange(-1, 14)})",
        lambda: f"""select({rng.choice(["1", "2", "3", "-1", "-2", "'#'"])}, 1, nil, {number(rng, 1)})""",
        lambda: f"(function() local t = {{[1] = 'a', [2.0] = 'b', [2^53] = 'c'}} t[{whole_number(rng, 1)}] = nil t[1.0] = t[2] return t[1], t[2], t[2^53 | 0], #t end)()",
        lambda: f"(function() local n, last = 0 for i = {bounds[0]}, {bounds[1]}, {step} do n = n + 1 last = i end return n, last end)()",
        lambda: f"(function() local n, last = 0 for i = {rng.choice(['math.mininteger', '-3', '1'])}, {rng.choice(['math.mininteger + 3', '-math.huge', '2.5', '-2.5', '-1e300'])} do n = n + 1 last = i if n == 9 then break end end return n, last end)()",
        lambda: f"table.concat(table.move({{1, 2, 3, 4, 5}}, {rng.randrange(1, 4)}, {rng.randrange(0, 6)}, {rng.randrange(1, 6)}), ',')",
        lambda: f"math.type({number(rng, 1)}), math.modf({number(rng, 1)})",
        lambda: f"math.ult({whole_number(rng, 1)}, {whole_number(rng, 1)}), rawequal({literal(rng)}, {literal(rng)}), rawlen({t})",
    )


def gaps(rng):
    """The length of a table written with nils, whose last item is not nil."""
    items = [rng.choice(["nil", "nil", "1", "'a'"]) for _ in range(rng.randrange(0, 9))] + [rng.choice(["3", "false"])]
    return rng.choice(["#{%s}", "#{%s}", "#table.pack(%s)", "#{table.unpack({%s}, 1, " + str(len(items)) + ")}", "table.concat({n = 1, #{%s}})"]) % ", ".join(items)


def reckon(rng):
    return pick(
        rng,
        lambda: f"show(table.pack({number(rng)}))",
        lambda: f"trace(string.format('%.17g', {number(rng)}))",
        lambda: f"trace(string.format('%.12g', {libm(rng)}))",
        lambda: f"show(table.pack({texts(rng)}))",
        lambda: f"show(table.pack({texts(rng)}))",
        lambda: f"show(table.pack({tables(rng)}))",
        lambda: f"show(table.pack({gaps(rng)}))",
    )


def draw(rng):
    if rng.random() < 1 / 3:
        return reckon(rng)
    if rng.random() < 0.5:
        return cart_call(rng)
    c = rng.randrange(0, 18)
    p = lambda n: ", ".join(str(coord(rng)) for _ in range(n))
    return rng.choice(
        [
            lambda: f"line({p(4)}, {c})",
            lambda: f"line({p(4)}, {c})",
            lambda: f"tri({', '.join(str(rng.choice([coord(rng)] * 9 + ['math.huge', '-math.huge', '(0/0)', '1e10', '-3e9'])) for _ in range(6))}, {c})",
            lambda: f"tri({p(6)}, {c})",
            lambda: f"rect({p(2)}, {size(rng)}, {size(rng)}, {c})",
            lambda: f"rectb({p(2)}, {size(rng)}, {size(rng)}, {c})",
            lambda: f"circ({p(2)}, {size(rng)}, {c})",
            lambda: f"circb({p(2)}, {size(rng)}, {c})",
            lambda: f"pix({p(2)}, {c})",
            lambda: f"trace(pix({p(2)}))",
        ]
    )()


# A cart's own values for the names that Lua's library and map read, set once the cart has kept what it calls itself.
# Not tostring: TIC-80's own trace and print call the global one
OWN = ["type", "error", "pairs", "ipairs", "next", "select", "mget", "spr", "math", "string", "table", "assert", "rawget", "rawlen", "rawset", "tonumber", "coroutine"]


def cart(rng):
    lines = [f" if t == {k % FRAMES} then {draw(rng)} end" for k in range(30 * FRAMES)]
    # the cart keeps what it calls itself in locals, and then its globals hold something else
    keep = "local type, tostring, select, rawequal, rawlen, tonumber, string, math, table, mget, spr = type, tostring, select, rawequal, rawlen, tonumber, string, math, table, mget, spr\n"
    own = "".join(f" {name} = {rng.choice(['nil', '1', repr('enemy'), '{1, 2}'])}" for name in rng.sample(OWN, rng.randrange(0, len(OWN))))
    fields = "".join(f" {name} = {rng.choice(['nil', '1'])}" for name in rng.sample(["string.gmatch", "string.find", "table.concat", "table.unpack", "math.floor", "math.type"], 2))
    lines.append(f" if t == {FRAMES - 1} then{fields} trace((('abc'):gsub('b', 'x'))) trace(math.modf(2.5)) map(0, 0, 2, 2) local u = {{3, 1, 2}} table.sort(u) trace(u[1]) end")
    return "-- script: lua\nfunction spoil()" + own + " end\n" + keep + "t = -1\nfunction show(r) for i = 1, r.n do trace(tostring(r[i])) end end\nfunction TIC()\n if t == -1 then spoil() end\n t = t + 1\n cls(t)\n" + "\n".join(lines) + "\nend\n" + data(rng)


rng = random.Random(SEED)
tmp = tempfile.mkdtemp(prefix="slap-tic80-")
carts = {f"f{SEED}-{i}.lua": cart(rng) for i in range(N)}
for name, text in carts.items():
    with open(os.path.join(tmp, name), "w") as f:
        f.write(text)
SRC = harness.source("lua-run").encode()


def ours(name):
    return subprocess.run(["./slap", os.path.join(tmp, name), str(FRAMES)], input=SRC, capture_output=True, timeout=60)


def theirs():
    """One ssh: a tar of the carts in, then each cart's name and its output."""
    tar = io.BytesIO()
    with tarfile.open(fileobj=tar, mode="w") as t:
        for name in carts:
            t.add(os.path.join(tmp, name), name)
    run = f"d=$(mktemp -d) && tar -xC $d && for c in $d/*.lua; do echo \"@@ $(basename $c)\"; timeout 10 ~/tic80-ref/dump $c {FRAMES}; done; rm -r $d"
    r = subprocess.run(["ssh", "-o", "ConnectTimeout=10", PC, run], input=tar.getvalue(), capture_output=True, timeout=120)
    got = dict(part.partition("\n")[::2] for part in r.stdout.decode().split("@@ ")[1:])
    if set(got) != set(carts) or any(len(t.split("\n")) < H for t in got.values()):
        sys.exit(f"fuzz: expected {N} renders from ~/tic80-ref/dump on {PC}, got {len(got)} (ssh exit {r.returncode}): {r.stderr.decode()[-300:]}. Likely fix: run tests/tic80/build.sh")
    return got


with concurrent.futures.ThreadPoolExecutor(5) as pool:
    ref = pool.submit(theirs)
    got = dict(zip(carts, pool.map(ours, carts)))
    want = ref.result()
bad = 0
for name, r in got.items():
    a, b = r.stdout.decode().split("\n"), want[name].split("\n")
    if r.returncode == 0 and a == b:
        continue
    bad += 1
    print(f"{os.path.join(tmp, name)}: exit {r.returncode} {r.stderr.decode().strip()[:200]}")
    traces = len(b) - H - 1
    if a[:traces] != b[:traces] or len(a) != len(b):
        odd = [(x, y) for x, y in itertools.zip_longest(a[: max(traces, len(a) - H - 1)], b[:traces]) if x != y]
        print(f"  {len(odd)} traces differ, first (lua.slap, tic80) = {odd[:2]}")
        continue
    diff = [(x, y) for y in range(H) for x in range(W) if a[traces + y][x] != b[traces + y][x]]
    for x, y in diff[:3]:
        print(f"  pixel {x},{y}: lua.slap {a[traces + y][x]}, tic80 {b[traces + y][x]} ({len(diff)} pixels differ)")
print(f"fuzz: {N - bad} of {N} carts match TIC-80; carts in {tmp}")
sys.exit(1 if bad else 0)
