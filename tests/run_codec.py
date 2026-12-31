#!/usr/bin/env python3
"""Integration test for examples/banner.slap and examples/plasma.slap: render a
real bitmap font to text and a real plasma to a TGA, then check the results from
outside Slap -- the glyph bitmap against the font file, the image against the
TGA spec."""

import os, subprocess, sys, tempfile

sys.path.insert(0, os.path.dirname(__file__))
import harness

FONT = "fonts/atari8.uf1"
check, count = harness.make_check("codec")

BANNER_SRC = harness.source("strings formats banner")
PLASMA_SRC = harness.source("strings formats plasma")


def run(src, *argv):
    return subprocess.run([harness.BIN, *argv], input=src, capture_output=True, text=True, timeout=60)


# ===== banner.slap =====

r = run(BANNER_SRC, "S", FONT)
r8 = run(BANNER_SRC, "A", "fonts/acorn8-regular.uf1")
check("banner-inked-space", r8.returncode == 0, r8.stderr[:300])
check("banner-exit", r.returncode == 0, r.stderr[:300])
rows = r.stdout.split("\n")[:-1]
check("banner-8-rows", len(rows) == 8, repr(rows))
# The exact bitmap of 'S' in atari8.uf1. This is what catches a glyph offset
# that is off by one byte or one glyph, and an LSB-first icn-decode -- both of
# which still produce eight plausible-looking rows.
check(
    "banner-S-bitmap",
    rows
    == [
        "  ####  ",
        " ##  ## ",
        " ##     ",
        "  ####  ",
        "     ## ",
        " ##  ## ",
        "  ####  ",
        "        ",
    ],
    repr(rows),
)
# every row is the glyph's advance width wide, from the font's own width table
width = open(FONT, "rb").read()[ord("S")]
check("banner-width-from-table", all(len(x) == width for x in rows), f"want {width}")

r = run(BANNER_SRC, " ", FONT)
check("banner-space-blank", r.returncode == 0 and set(r.stdout) == {" ", "\n"}, repr(r.stdout) + r.stderr[-300:])

r = run(BANNER_SRC, "SLAP", FONT)
check(
    "banner-multichar", len(r.stdout.split("\n")[0]) == 4 * width, repr(r.stdout[:40])
)
check(
    "banner-default-font", run(BANNER_SRC).stdout == r.stdout, "default is SLAP/atari8"
)
check("banner-other-uf1", run(BANNER_SRC, "A", "fonts/orca8.uf1").returncode == 0)

# .uf2 and .uf3 are the same layout at 32 and 72 bytes per glyph; decoding one
# as .uf1 would produce eight rows of nonsense rather than an error
for font, stride in [("fonts/chicago12.uf2", 32), ("fonts/times24.uf3", 72)]:
    r = run(BANNER_SRC, "A", font)
    check(f"banner-reject-{stride}", r.returncode != 0, font)
    check(
        f"banner-reject-{stride}-names-stride",
        f"has {stride} bytes per glyph" in r.stderr,
        repr(r.stderr[:200]),
    )
    check(f"banner-reject-{stride}-suggests", ".uf1 only" in r.stderr)

r = run(BANNER_SRC, "A", "fonts/nope.uf1")
check(
    "banner-missing-font",
    r.returncode != 0 and "cannot read" in r.stderr,
    repr(r.stderr[:160]),
)

# A small text can stand for a large output, so two decoders stop at a limit. Here it is made small.
FORMATS, LIMIT = harness.source("formats"), "16777216 =FORMATS-MAX"
assert FORMATS.count(LIMIT) == 1
r = run(FORMATS.replace(LIMIT, "1000 =FORMATS-MAX") + """
('x let {'ok (len int-str) 'no ()} case say) 'told let
pile (100 (drop 65 itob push) for 2 (drop 10 itob push 65 itob push) for) build 'wide let
wide gly-decode ('pixels at ok) then 0 told  wide 102 take gly-decode ('pixels at ok) then 0 told
pile (251 (drop 10 itob push) for) build gly-decode ('pixels at ok) then 0 told
pile (0 itob push 97 itob push 3 (drop 255 itob push 255 itob push 0 itob push) for) build ulz-decode 0 told
pile (0 itob push 97 itob push 249 (drop 128 itob push 0 itob push) for) build ulz-decode 0 told
pile (0 itob push 97 itob push 250 (drop 128 itob push 0 itob push) for) build ulz-decode 0 told
""")
check("formats-limit", r.stdout.splitlines() == ["gly: more than 1000 pixels", "800", "gly: more than 1000 pixels", "ulz: more than 1000 bytes", "997", "ulz: more than 1000 bytes"], r.stdout + r.stderr)

with tempfile.TemporaryDirectory() as d:
    lines = os.path.join(d, "lines")
    with open(lines, "wb") as f:
        f.write(b"\n" * 40_000_000)
    r = run(FORMATS + "args 0 get must read must gly-decode {'ok (drop \"an image\") 'no ()} case say", lines)
check("gly-long-text", r.stdout == "gly: more than 16777216 pixels\n", r.stdout + r.stderr[-300:])

# ===== plasma.slap =====

with tempfile.TemporaryDirectory() as d:
    out = os.path.join(d, "p.tga")

    r = run(PLASMA_SRC, out, "48")
    check("plasma-exit", r.returncode == 0, r.stderr[:400])
    check("plasma-reports", "48x48" in r.stdout, repr(r.stdout))

    raw = open(out, "rb").read()
    check("plasma-size", len(raw) == 18 + 48 * 48 * 3, len(raw))
    check("plasma-id-len", raw[0] == 0)
    check("plasma-no-colormap", raw[1] == 0)
    check("plasma-type-2", raw[2] == 2, "uncompressed true-color")
    check("plasma-cmap-spec-zero", raw[3:12] == b"\x00" * 9)
    # little-endian 16-bit width and height
    check("plasma-w", raw[12] | (raw[13] << 8) == 48, (raw[12], raw[13]))
    check("plasma-h", raw[14] | (raw[15] << 8) == 48, (raw[14], raw[15]))
    check("plasma-depth", raw[16] == 24)
    check("plasma-descriptor", raw[17] == 0, "0 means bottom-left origin")

    px = raw[18:]
    check("plasma-not-uniform", len(set(px)) > 16, len(set(px)))
    check("plasma-uses-full-range", max(px) > 200 and min(px) < 40, (min(px), max(px)))

    def lum(i):
        b, g, r_ = px[i * 3], px[i * 3 + 1], px[i * 3 + 2]
        return (r_ * 299 + g * 587 + b * 114) / 1000

    # The vignette is exp(-r^2), so the middle is bright and the corners are
    # dark. Scrambled row order, swapped channels or a broken field would not
    # keep that gradient, and it holds without pinning any exact pixel -- which
    # matters because fexp/flog/fatan2 are libm and may differ in the last bits.
    n = 48
    centre = sum(lum(y * n + x) for y in range(20, 28) for x in range(20, 28)) / 64
    corners = (
        sum(lum(y * n + x) for y in (0, 1, n - 2, n - 1) for x in (0, 1, n - 2, n - 1))
        / 16
    )
    check(
        "plasma-vignette",
        centre > corners + 30,
        f"centre {centre:.1f} corners {corners:.1f}",
    )

    # nothing here reads a clock or `random`, so two runs must agree byte for byte
    out2 = os.path.join(d, "p2.tga")
    run(PLASMA_SRC, out2, "48")
    check("plasma-deterministic", open(out2, "rb").read() == raw)

    # past the old 73x73 limit that cat's 16384-slot cap imposed
    r = run(PLASMA_SRC, os.path.join(d, "big.tga"), "100")
    check("plasma-100-ok", r.returncode == 0, r.stderr[:300])
    check(
        "plasma-100-size",
        os.path.getsize(os.path.join(d, "big.tga")) == 18 + 100 * 100 * 3,
    )

    r = run(PLASMA_SRC, os.path.join(d, "zero.tga"), "0")
    check("plasma-zero-refused", r.returncode != 0 and "at least 1" in r.stderr)
    r = run(PLASMA_SRC, os.path.join(d, "abc.tga"), "4x")
    check("plasma-size-not-a-number", r.returncode != 0 and "plasma: expected a whole number as the size, got 4x" in r.stderr, r.stderr[-300:])

print(f"codec: {count[0]} checks passed")
