#!/usr/bin/env python3
"""Random tic80 carts, run in lua.slap and in TIC-80's core on pc (build.sh
builds the dumper there). It prints every cart whose screen or trace differs.
Not part of make test, since it needs pc.

    python3 tests/tic80/fuzz.py [carts] [seed]

A cart draws 30 shapes a frame for 2 frames, with corners inside the screen, on
its edges and far off it. A fraction is a multiple of 1/4, which 16.16 and a
float both hold. Half of the shapes are text, sprites and maps, from random tiles, map rows and
palettes at the cart's end. The carts stay in the scratch directory that it names."""

import concurrent.futures, io, os, random, subprocess, sys, tarfile, tempfile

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


def draw(rng):
    if rng.random() < 0.5:
        return cart_call(rng)
    c = rng.randrange(0, 18)
    p = lambda n: ", ".join(str(coord(rng)) for _ in range(n))
    return rng.choice(
        [
            lambda: f"line({p(4)}, {c})",
            lambda: f"line({p(4)}, {c})",
            lambda: f"tri({p(6)}, {c})",
            lambda: f"tri({p(6)}, {c})",
            lambda: f"rect({p(2)}, {size(rng)}, {size(rng)}, {c})",
            lambda: f"rectb({p(2)}, {size(rng)}, {size(rng)}, {c})",
            lambda: f"circ({p(2)}, {size(rng)}, {c})",
            lambda: f"circb({p(2)}, {size(rng)}, {c})",
            lambda: f"pix({p(2)}, {c})",
            lambda: f"trace(pix({p(2)}))",
        ]
    )()


def cart(rng):
    lines = [f" if t == {k % FRAMES} then {draw(rng)} end" for k in range(30 * FRAMES)]
    return "-- script: lua\nt = -1\nfunction TIC()\n t = t + 1\n cls(t)\n" + "\n".join(lines) + "\nend\n" + data(rng)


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
        print(f"  trace: lua.slap {a[:traces]}, tic80 {b[:traces]}")
        continue
    diff = [(x, y) for y in range(H) for x in range(W) if a[traces + y][x] != b[traces + y][x]]
    for x, y in diff[:3]:
        print(f"  pixel {x},{y}: lua.slap {a[traces + y][x]}, tic80 {b[traces + y][x]} ({len(diff)} pixels differ)")
print(f"fuzz: {N - bad} of {N} carts match TIC-80; carts in {tmp}")
sys.exit(1 if bad else 0)
