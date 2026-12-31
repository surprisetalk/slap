#!/usr/bin/env python3
"""Run every check in parallel. `suite.py` is `make test`, `suite.py slow` is
`make test-slow`, `suite.py push` is `.githooks/pre-push`, and `suite.py status`
is `make status`."""

import concurrent.futures, glob, hashlib, json, os, random, re, resource, shlex, shutil, signal, socket, ssl, subprocess, sys, tempfile, threading, time

sys.path.insert(0, os.path.dirname(__file__))
import harness

# Euler problems that take about a second of CPU each. push() runs them.
SLOW_EULER = {14, 23, 34}
TIMEOUT = 60
SCRATCH = tempfile.mkdtemp(prefix="slap-suite-")


def lib(*names):
    return " ".join(f"examples/lib/{n}.slap" for n in names)


# A shell command: each program, run after the libraries, exits 1 with its message on stderr.
def refuses(files, cases):
    q = shlex.quote
    run = (
        f'out=$({{ cat {files}; echo "$1"; }} | ./slap 2>&1 >/dev/null); test $? -eq 1 && grep -qF -- "$2" <<<"$out"'
        ' || { printf "%s\\n" "$1" "$out" >&2; false; }'
    )
    return f"w() {{ {run}; }}; " + " && ".join(f"w {q(p)} {q(m)}" for p, m in cases)


def euler(path):
    m = re.search(r"^-- Answer: (\S+)", open(path).read(), re.M)
    if not m:
        return f"echo '{path} has no -- Answer: line' >&2; false", None
    return (
        f"cat {lib('strings')} {path} | ./slap",
        lambda out, want=m.group(1): out.strip().splitlines()[-1:] == [want],
    )


SDL_GUARD = (
    "test -x ./slap-sdl || { echo 'no ./slap-sdl: run make slap-sdl' >&2; exit 1; };"
)
# fill-rect exists only in slap-sdl. A rect this large takes minutes unless it is clipped before it draws.
FILL_RECT = (
    SDL_GUARD
    + ' out=$(echo "0 (drop 0 0 1000000000 1000000000 3 fill-rect \\"drew\\" fail) \'tick on (drop) show" | ./slap-sdl --headless 2>&1);'
    ' test $? -eq 1 && grep -q drew <<<"$out"'
)
# A color outside 0-3 dies naming the word and the color, also for a pixel off the canvas.
BAD_COLOR = (
    SDL_GUARD
    + " for c in '0 0 4 pixel:pixel: color 4 is not 0-3' '-1 -1 9 pixel:pixel: color 9 is not 0-3'"
    " '4 clear:clear: color 4 is not 0-3' '0 0 1 1 -1 fill-rect:fill-rect: color -1 is not 0-3'; do"
    ' out=$(echo "0 (drop ${c%%:*}) \'tick on (drop) show" | ./slap-sdl --headless 2>&1);'
    ' test $? -eq 1 && grep -qF "${c#*:}" <<<"$out" || exit 1; done'
)
# play: headless, it takes the record and queues nothing. On SDL's dummy driver, which drains
# silently at the rate, a second of silence stays mostly queued until an empty pcm clears it. A rate
# outside 8000-384000, a pcm cut inside a frame and a byte past 255 die, headless too.
PLAY = (
    SDL_GUARD
    + ' test "$(echo "{\'rate 44100 \'pcm [1 2 3 4]} play queued print" | ./slap-sdl --headless)" = 0 || exit 1;'
    " echo \"{'rate 44100 'pcm 0 176400 range (drop 0) each} play queued 100000 gt assert"
    " {'rate 0 'pcm []} play queued 0 eq assert\" | SDL_AUDIODRIVER=dummy SDL_AUDIO_DRIVER=dummy ./slap-sdl || exit 1;"
    " for c in \"{'rate 4 'pcm [1 2 3 4]}:the rate is 4 Hz; expected 8000 to 384000\""
    " \"{'rate 44100 'pcm [1 2 3]}:the pcm holds 3 bytes, which is not a whole number of frames\""
    " \"{'rate 44100 'pcm [1 2 999 4]}:byte 2 of the pcm is 999, outside 0-255\"; do"
    ' out=$(echo "${c%%:*} play" | ./slap-sdl --headless 2>&1);'
    ' test $? -eq 1 && grep -qF "${c#*:}" <<<"$out" || exit 1; done'
)
# A headless run sends 'resize 640 480 once, then runs the tick handlers and the render body
# each frame until a handler fails.
HEADLESS = (
    SDL_GUARD + " e=$(mktemp); trap 'rm -f $e' EXIT;"
    ' out=$(echo "0 (swap print print) \'resize on (drop 1 plus dup 3 eq (\\"stop\\" fail) () if) \'tick on (print) show" | ./slap-sdl --headless 2>$e);'
    ' test $? -eq 1 && test "$(tr "\\n" " " <<<"$out")" = "640 480 1 2 " && grep -q stop $e'
)


# A headless run never ends on its own, so a demo check stops it at frame 15. The check binds
# the demo's resize, key and mouse handlers as words (test-resize, test-keydown, ...), runs the
# probe each frame, and
# calls test-resize with 0 0 at frame 5 and 1920 1080 at frame 10, so a demo that divides by
# its size dies. The canvas stays 640x480, and pixel and fill-rect clip.
def drive_demo(files, probe="", args=()):
    src = harness.cat(*files)
    end = re.search(r"\bshow\s*\Z", src)
    head = src[: end.start()] if end else src
    n = head.count("'resize on")
    if n != 1 or not end:
        return (
            None,
            f"{files[-1]} must register one 'resize handler (found {n}) and end with show",
        )
    for ev in [
        "resize",
        "keydown",
        "keyup",
        "text",
        "mousedown",
        "mouseup",
        "mousemove",
    ]:
        if head.count(f"'{ev} on") == 1:
            head = head.replace(f"'{ev} on", f"'test-{ev} let (test-{ev}) '{ev} on")
    driver = (
        f"('test-frame let {probe}"
        " test-frame 5 eq (0 0 test-resize) () if"
        " test-frame 10 eq (1920 1080 test-resize) () if"
        ' test-frame 15 eq ("test-done" fail) () if) \'tick on\n'
    )
    try:
        r = subprocess.run(
            ["./slap-sdl", "--headless", *args],
            input=head + driver + "show\n",
            capture_output=True,
            text=True,
            timeout=TIMEOUT,
        )
    except subprocess.TimeoutExpired:
        return None, f"timed out after {TIMEOUT} s"
    # The driver's fail prints test-done alone under a runtime error's header. A type error quotes the
    # driver's source line instead, so "test-done" anywhere in stderr does not prove the demo ran.
    if r.returncode != 1 or not re.search(
        r"^-- ERROR .*\n\n    test-done$", r.stderr, re.M
    ):
        return None, r.stdout[-2000:] + r.stderr[-4000:]
    return r.stdout, None


# A bounced WAV: the 44-byte header for 44.1 kHz 16-bit stereo, sizes that match the file, and at
# least the note's 0.5 s of audio.
def midi_wav_ok(path):
    try:
        w = open(path, "rb").read()
    except OSError:
        return False
    n = len(w) - 44
    return (
        w[:4] == b"RIFF"
        and w[8:16] == b"WAVEfmt "
        and w[36:40] == b"data"
        and int.from_bytes(w[4:8], "little") == len(w) - 8
        and int.from_bytes(w[40:44], "little") == n
        and w[20:36]
        == bytes([1, 0, 2, 0])
        + (44100).to_bytes(4, "little")
        + (176400).to_bytes(4, "little")
        + bytes([4, 0, 16, 0])
        and n % 4 == 0
        and n >= 88200
    )


FEED_LIBS = lib("strings", "http", "xml", "rss", "cbor", "icn", "ufx", "ui")


# Each test file's pcm from the slap decoders, as its length and SHA-256. They were recorded when
# the C decoders they replaced still ran beside them: flac and wav equal to dr_flac's and dr_wav's
# pcm byte for byte, mp3 within 1 of minimp3's in every sample. tests/audio/chord holds 5 s of a
# chord, out of the audio app's sight; the pre-push decodes it, the suite the short files.
PCM = {
    "tests/audio/tone.flac": (
        17640,
        "42ffdc88e7887b17c7b135d3c547d7572edc054670ea634e7c7966917e65d7a5",
    ),
    "tests/audio/mono48.flac": (
        9600,
        "e2b99e54667f5ceb5d47ae7e7544b3b35058a2e8e83b4466ec38107020a0ef82",
    ),
    "tests/audio/chord/5s.flac": (
        882000,
        "be528153d41fcfc5acd28a3759f15f1822be4f5803f61573cc420f8b5960c5a0",
    ),
    "tests/audio/tone.mp3": (
        23040,
        "735b23b3007cab2d2c059259bb968247752bcc06198755b1bb130884893aa68e",
    ),
    "tests/audio/chord/5s.mp3": (
        882000,
        "8746e71268b0bf7fe300c73100cb5f487973a3967e3c79217bb9ce06f0ad192d",
    ),
    # streams written bit by bit, for what LAME never makes: mixed blocks at each rate, MPEG-2 intensity stereo with
    # its marks for no position, and a reservoir of 511 bytes. The hashes are examples/lib/mp3.slap's own, not a C decoder's
    "tests/audio/rare/1.mp3": (
        4608,
        "13862629948387a0edefc1310dfb85844082790ca6b566ec940d242ce1367564",
    ),
    "tests/audio/rare/2.mp3": (
        9216,
        "ba6015c9717defd6f6c2eef8ac6a674dd1f7e7dab5ec4ce93b1200a24640767f",
    ),
    "tests/audio/rare/3.mp3": (
        18432,
        "78b33037ba77d807d3e3a3fc84ed1c2f58e2f62ab6c749e655be28b3421c989e",
    ),
    "tests/audio/rare/4.mp3": (
        16128,
        "331fec6deab47a37a33b9c84879413604dbeede1d06d3dc8232f3477108e0579",
    ),
    "tests/audio/tone.wav": (
        17640,
        "42ffdc88e7887b17c7b135d3c547d7572edc054670ea634e7c7966917e65d7a5",
    ),
}


def decoder_gives(fmt, paths):
    def check():
        for path in paths:
            out = os.path.join(SCRATCH, f"{fmt}-{os.path.basename(path)}.pcm")
            prog = f'"{path}" read must {fmt}-decode must \'pcm at "{out}" swap write must drop\n'
            r = subprocess.run(
                ["./slap"],
                input=harness.cat(lib("strings"), lib(fmt)) + prog,
                capture_output=True,
                text=True,
                timeout=TIMEOUT,
            )
            if r.returncode:
                return False, f"{path}: exit {r.returncode}: {r.stderr[-1000:]}"
            pcm = open(out, "rb").read()
            got = (len(pcm), hashlib.sha256(pcm).hexdigest())
            if got != PCM[path]:
                return (
                    False,
                    f"{path}: expected {PCM[path][0]} bytes of pcm with SHA-256 {PCM[path][1]}, got {got[0]} with {got[1]}",
                )
        return True, ""

    return check


# A WAV past 64 MiB opens in the audio app and gives its first chunk. The file is sparse, so its 64 MiB of silence costs no disk.
def big_wav():
    path = os.path.join(SCRATCH, "big.wav")
    n = (64 << 20) + 4
    with open(path, "wb") as f:
        f.write(
            b"RIFF"
            + (n + 36).to_bytes(4, "little")
            + b"WAVEfmt "
            + (16).to_bytes(4, "little")
        )
        f.write(
            bytes([1, 0, 2, 0])
            + (44100).to_bytes(4, "little")
            + (176400).to_bytes(4, "little")
            + bytes([4, 0, 16, 0])
        )
        f.write(b"data" + n.to_bytes(4, "little"))
        f.truncate(44 + n)
    libs = lib("strings", "cbor", "icn", "ufx", "ui", "wav", "flac", "mp3")
    r = subprocess.run(
        [
            "bash",
            "-o",
            "pipefail",
            "-c",
            f"cat {libs} examples/audio-app.slap - | ./slap",
        ],
        input=f'"{path}" open-track len nip print next-dec must len nip print\n',
        capture_output=True,
        text=True,
        timeout=TIMEOUT,
    )
    os.remove(path)
    return r.returncode == 0 and r.stdout.split() == ["0", "32768"], r.stdout[
        -2000:
    ] + r.stderr[-2000:]


def headless_demo(files, ok, probe="", args=()):
    def check():
        out, err = drive_demo(files, probe, args)
        return (False, err) if err else (ok is None or ok(out), out[-2000:])

    check.__name__ = f"headless_demo({' '.join(files)})"
    return check


# raycast: each key sets only its own flag ('keys: forward, back, left, right, turn left, turn
# right), the left arrow turns, and two runs start facing different directions.
RAYCAST_KEYS = {
    119: 0,
    1073741906: 0,
    115: 1,
    1073741905: 1,
    97: 2,
    100: 3,
    1073741904: 4,
    1073741903: 5,
}
RAYCAST_FLAGS = " ".join(f"{i} get must print" for i in range(6))
RAYCAST_PROBE = (
    "test-frame 0 eq (dup 'ang at print) () if"
    + "".join(
        f" test-frame {f} eq ({k} test-keydown dup 'keys at {RAYCAST_FLAGS} drop {k} test-keyup) () if"
        for f, k in enumerate(RAYCAST_KEYS, 1)
    )
    + " test-frame 9 eq (1073741904 test-keydown) () if"
    + " test-frame 10 eq (dup 'ang at print 1073741904 test-keyup) () if"
)


def raycast_keys():
    want = [
        ["1.0" if i == slot else "0.0" for i in range(6)]
        for slot in RAYCAST_KEYS.values()
    ]
    starts = []
    for _ in range(2):
        out, err = drive_demo(
            ["examples/raycast.slap", "examples/raycast-sdl.slap"], RAYCAST_PROBE
        )
        if err:
            return False, err
        v = out.split()[-50:]
        flags = [v[1 + 6 * i : 7 + 6 * i] for i in range(8)]
        if "raycast-selftest-ok" not in out or flags != want or v[0] == v[-1]:
            return (
                False,
                "want the start angle, one flag per key, then a turned angle:\n" + out,
            )
        starts.append(v[0])
    return starts[0] != starts[1], f"both runs start at angle {starts[0]}"


# life draws the grid on the frame where 'drawn equals 'frame. A mouse edit and its mouseup
# draw on the next frame, no generation runs while the button is down, a resize draws on the
# next frame, a generation runs on every third tick, and a 1920x1080 canvas holds 213x120 cells.
LIFE_PROBE = (
    "test-frame 1 eq (10 10 test-mousedown dup 'drawn at print dup 'frame at print) () if"
    " test-frame 2 eq (dup 'drawn at print dup 'frame at print) () if"
    " test-frame 3 eq (dup 'drawn at print 10 10 test-mouseup) () if"
    " test-frame 4 eq (dup 'drawn at print dup 'frame at print) () if"
    " test-frame 11 eq (dup 'drawn at print dup 'frame at print dup 'w at print dup 'h at print) () if"
    " test-frame 12 eq (dup 'drawn at print) () if"
    " test-frame 13 eq (dup 'drawn at print) () if"
)
LIFE_OUT = "2 1 2 2 2 4 4 11 11 213 120 12 12".split()

# flock: the mouse point is the canvas center until the mouse moves, then the mouse,
# kept on the canvas: the 0x0 canvas of frame 5 holds only 0 0, and the 1920x1080
# canvas of frame 10 clamps the mouse at 5000 300 to 1919 300.
FLOCK_PROBE = (
    "test-frame 0 eq (dup 'mx at print dup 'my at print) () if"
    " test-frame 1 eq (5000 300 test-mousemove) () if"
    " test-frame 6 eq (dup 'mx at print dup 'my at print) () if"
    " test-frame 11 eq (dup 'mx at print dup 'my at print) () if"
)
FLOCK_OUT = "320 240 0 0 1919 300".split()


# Drawing before show has no canvas to draw on, so it dies.
NO_CANVAS = (
    SDL_GUARD
    + " for c in '0 0 1 pixel:pixel: no canvas yet' '1 clear:clear: no canvas yet' '0 0 1 1 1 fill-rect:fill-rect: no canvas yet'; do"
    ' out=$(echo "${c%%:*} 0 (drop) \'tick on (drop) show" | ./slap-sdl --headless 2>&1);'
    ' test $? -eq 1 && grep -qF "${c#*:}" <<<"$out" || exit 1; done'
)
# Without SDL2, make test only type-checks the SDL demos, and its step "slap-sdl builds" fails.
HAS_SDL = shutil.which("sdl2-config") is not None
# make status reads these from .status.json, which .githooks/pre-push writes.
LIVE = [
    "https-get fetches https://example.com with status 200.",
    "The feed app reads a real https feed and saves a read mark.",
]


# SDL and network samples cannot run here; they must still type-check.
def readme_sample(code):
    def check():
        flags = ["--check"] if re.search(
            r"\b(show|on|tcp-\w+)\b", re.sub(r"--.*", "", code)
        ) else []
        r = subprocess.run(
            ["./slap", *flags],
            input=harness.cat(lib("strings")) + code,
            capture_output=True,
            text=True,
            timeout=TIMEOUT,
        )
        return r.returncode == 0, code + r.stderr[-1000:]

    return check


def docs_name_files():
    docs = open("readme.md").read() + open("claude.md").read()
    paths = set(re.findall(r"\b(?:examples|tests|fonts|assets)/[\w./-]*\w\.\w+", docs))
    missing = sorted(p for p in paths if not os.path.exists(p))
    return not missing, f"the docs name files that do not exist: {missing}"


# clang finds its warnings before it writes any code. gcc finds some only as it optimizes, so it builds, without make slap's -flto.
def no_warnings():
    out = lambda *cmd: subprocess.run(cmd, capture_output=True, text=True).stdout
    how = (
        ["-fsyntax-only"]
        if "clang" in out("cc", "--version")
        else ["-O3", "-c", "-o", os.path.join(SCRATCH, "slap-warn.o")]
    )
    r = subprocess.run(
        ["cc", "-std=c99", "-Wall", "-Wextra", "-D_POSIX_C_SOURCE=200809L", *how]
        + ["slap.c", *out("pkg-config", "--cflags", "openssl").split()],
        capture_output=True,
        text=True,
        timeout=TIMEOUT,
    )
    return r.returncode == 0 and "warning" not in r.stderr, r.stderr[-4000:]


DICT = 'dict "k" 1 insert'
# Each loop makes and drops a value 100,000 times. A leak of one dict per pass passes 30 MB.
# The box program runs 1,000,000 passes: a box's own header is 16 bytes. The last program cuts a
# 16 KB string into 2-byte chunks: chunks that each kept the string they were cut from would hold 67 MB.
STEADY = [
    "('x let (x)) 'mk let 0 (dup 100000 lt) (dup mk drop 1 plus) while 100000 eq assert",
    "('x let x 'a tag {'a (x plus)} case) 'f let 0 100000 (drop 5 f) repeat drop",
    f"0 1000000 (drop {DICT} box free 0) repeat drop",
    f"0 100000 (drop {{'b {DICT}}} drop 0) repeat drop",
    f"0 100000 (drop [] {DICT} push dup print len nip) repeat drop",
    f"0 100000 (drop [] {DICT} push [] {DICT} push eq) repeat drop",
    f"0 100000 (drop [] {DICT} push {DICT} push 0 get must drop 5 get nip drop 0) repeat drop",
    f"0 100000 (drop [] {DICT} push {DICT} push 1 take-n drop 0) repeat drop",
    f"0 100000 (drop [] {DICT} push {DICT} push 1 drop-n drop 0) repeat drop",
    f"0 100000 (drop [] {DICT} push {DICT} push {DICT} index-of must) repeat drop",
    f"0 100000 (drop {{'d {DICT} 'n 1}} 'n at) repeat drop",
    f"0 100000 (drop [] {DICT} push {DICT} push (drop 0) filter len nip) repeat drop",
    '"ab" 13 (dup cat) repeat 2 chunks len nip 8192 eq assert',
]


def steady():
    """A loop that makes and drops closures, frames and dicts holds steady memory."""
    bad = []
    for src in STEADY:
        err = tempfile.TemporaryFile()
        p = subprocess.Popen(
            ["./slap"], stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, stderr=err
        )
        p.stdin.write(src.encode())
        p.stdin.close()
        # os.wait4 is the only way to read one child's peak RSS, and it has no timeout.
        watchdog = threading.Timer(TIMEOUT, p.kill)
        watchdog.start()
        _, status, ru = os.wait4(p.pid, 0)
        watchdog.cancel()
        # ru_maxrss is bytes on macOS and KiB on Linux.
        mb = ru.ru_maxrss / (1 << 20 if sys.platform == "darwin" else 1 << 10)
        code = os.waitstatus_to_exitcode(status)
        if code != 0 or mb >= 16:
            err.seek(0)
            bad.append(
                f"exit {code}, peak RSS {mb:.0f} MB (limit 16): {src}\n"
                + err.read().decode()[-500:]
            )
    return not bad, "\n".join(bad)


def profile():
    """--profile prints folded stacks, one `a;b;c nanoseconds` line per call path, even when the program dies."""
    folded = re.compile(r"^[^ ;]+(;[^ ;]+)* [0-9]+$")

    def run(src):
        r = subprocess.run(
            ["./slap", "--profile"],
            input=src,
            capture_output=True,
            text=True,
            timeout=TIMEOUT,
        )
        return r.returncode, r.stderr.splitlines()

    code, lines = run(
        "(1 plus) 'inc2 let (0 (dup 1000 lt) (inc2) while) 'count let count drop\n"
    )
    if code != 0 or not lines or not all(folded.match(l) for l in lines):
        return False, f"plain run: exit {code}\n" + "\n".join(lines[:20])
    if not any(re.search(r"(^|;)count;while;inc2;plus [0-9]+$", l) for l in lines):
        return False, "no count;while;inc2;plus line:\n" + "\n".join(lines[:20])
    code, lines = run(
        "(0 (dup 3000 lt) (1 plus) while drop) 'pc let (1 (pc) () if) 'pb let (1 (pb) () if) 'pa let pa\n"
    )
    if code != 0 or not any(re.search(r"^pa;if;pb;if;pc;while", l) for l in lines):
        return False, "nested words under if must keep their own frames:\n" + "\n".join(
            lines[:20]
        )
    # Each copy of a list is charged to the word that made it; `r 'n at` copies one field, a scalar.
    code, lines = run(
        "0 1000 range (drop 1000) each 'xs let {'n 7 'xs xs} 'r let [[1000] [2000]] 'ys let\n"
        "(xs len nip) 'by-name let (r 'n at) 'by-field let (dup len nip nip) 'by-dup let\n"
        "3 (by-name drop by-field drop) repeat [1 2 3] by-dup drop ys 1 get must drop drop\n"
    )
    copies = [l for l in lines if l.startswith("copied ")]
    want = [
        "copied 24000 bytes, 3 times: xs in by-name",
        "copied 8000 bytes, 1 time: xs in the top level",
        "copied 3 bytes, 1 time: dup in by-dup",
        "copied 8 bytes, 1 time: get in the top level",
    ]
    if code != 0 or any(w not in copies for w in want) or any("by-field" in c for c in copies):
        return False, f"copy counts: exit {code}\nwant {want}\n" + "\n".join(copies)
    code, lines = run("(1 0 div) 'boom let boom\n")
    if code != 1 or not any(re.match(r"^boom;div [0-9]+$", l) for l in lines):
        return False, f"dying run: exit {code}\n" + "\n".join(lines[-20:])
    code, lines = run(
        "'odd? [int] [int] effect\n"
        "(dup 0 eq (drop 1) (1 sub odd?) if) 'even? let\n"
        "(dup 0 eq (drop 0) (1 sub even?) if) 'odd? let\n"
        "2000 even? drop\n"
    )
    if code != 0 or len(lines) > 20:
        return (
            False,
            f"mutual recursion: exit {code}, {len(lines)} lines (limit 20)\n"
            + "\n".join(lines[:30]),
        )
    return True, ""


def big_literal():
    """A literal whose checking grows the type pool is still checked: its type is read after the pool moves."""
    src = "{'a 1 'b " + "1 drop 2 " * 10000 + "}"
    r = subprocess.run(
        ["./slap", "--check"],
        input=src,
        capture_output=True,
        text=True,
        timeout=TIMEOUT,
    )
    ok = r.returncode == 1 and "each value follows its 'key" in r.stderr
    return ok, f"exit {r.returncode}\n{r.stdout[-500:]}{r.stderr[-1500:]}"


def timed_slap(src, limit, want='"no '):
    start = time.time()
    try:
        r = subprocess.run(
            ["./slap"], input=src, capture_output=True, text=True, timeout=limit
        )
    except subprocess.TimeoutExpired:
        return False, f"no answer within {limit} s"
    took = time.time() - start
    detail = f"{r.stdout.strip()} (after {took:.1f} s)"
    return r.returncode == 0 and r.stdout.startswith(want), detail + r.stderr[-2000:]


# write replaces a regular file whole: through symlinks (relative, absolute, in a subdirectory,
# a chain), keeping the mode, giving a new file 0666 minus the umask, and under a file size limit,
# where the old bytes survive and no temp file stays. Where a replacement cannot match the old file
# (a hard link, a directory the user may not write) it writes in place. A link loop is refused.
def write_replaces():
    # realpath: /var is a symlink on macOS, and resolving it would lengthen every path below
    d = os.path.realpath(tempfile.mkdtemp(prefix="slap-write-"))
    try:
        p = lambda *n: os.path.join(d, *n)
        for name, text in [
            ("t.txt", "old"),
            ("t2.txt", "old2"),
            ("h1", "old"),
            ("big.txt", "k" * 2000),
            ("deep.txt", "old"),
        ]:
            with open(p(name), "w") as f:
                f.write(text)
        os.chmod(p("t.txt"), 0o600)
        os.link(p("h1"), p("h2"))
        os.symlink("t.txt", p("link"))
        os.symlink("link", p("chain"))
        os.symlink(p("t2.txt"), p("abs"))
        os.mkdir(p("sub"))
        os.symlink("../t2.txt", p("sub", "rel"))
        os.symlink("made.txt", p("dangling"))
        os.symlink("loop", p("loop"))
        long = p("a" * 250)
        with open(long, "w") as f:
            f.write("old")
        os.mkdir(p("ro"))
        with open(p("ro", "f"), "w") as f:
            f.write("old")
        os.chmod(p("ro"), 0o555)
        q = lambda path: '"' + path + '"'
        prog = (
            " ".join(
                f'{q(path)} "{text}" write must drop'
                for path, text in [
                    (p("chain"), "new"),
                    (p("abs"), "abs"),
                    (p("sub", "rel"), "rel"),
                    (p("dangling"), "made"),
                    ("/dev/null", "x"),
                    (p("h1"), "hard"),
                    (long, "long"),
                    (p("ro", "f"), "ro"),
                    # 1021-1022 bytes: the temp name, 3 bytes longer, passes macOS's PATH_MAX of 1024
                    (d + "/" + "./" * ((1013 - len(d)) // 2) + "deep.txt", "deep"),
                ]
            )
            + f' {q(p("loop"))} "x" write {{\'ok (drop "wrote" print) \'no (print)}} case'
        )
        r = subprocess.run(
            ["prototype/pile"],
            input=prog,
            capture_output=True,
            text=True,
            timeout=10,
            preexec_fn=lambda: os.umask(0o022),
        )
        os.chmod(p("ro"), 0o755)
        if r.returncode:
            return False, r.stderr[-1000:]
        fails = []
        if r.stdout != f'{p("loop")}: Too many levels of symbolic links\n':
            fails.append(f"a symlink loop must be refused, got {r.stdout!r}")
        for path, want in [
            ("t.txt", "new"),
            ("t2.txt", "rel"),
            ("made.txt", "made"),
            ("h1", "hard"),
            ("h2", "hard"),
            ("deep.txt", "deep"),
            ("a" * 250, "long"),
            (os.path.join("ro", "f"), "ro"),
        ]:
            if open(p(path)).read() != want:
                fails.append(
                    f"{path} holds {open(p(path)).read()!r}, expected {want!r}"
                )
        if not all(
            os.path.islink(p(n))
            for n in ("link", "chain", "abs", "dangling", os.path.join("sub", "rel"))
        ):
            fails.append("a write through a symlink must keep the link")
        for path, mode in [("t.txt", 0o600), ("made.txt", 0o644)]:
            if os.stat(p(path)).st_mode & 0o777 != mode:
                fails.append(
                    f"{path} has mode {oct(os.stat(p(path)).st_mode & 0o777)}, expected {oct(mode)}"
                )
        r = subprocess.run(
            ["prototype/pile"],
            input=q(p("big.txt"))
            + """ pile 3000 (107 itob push) repeat () build write {'ok (drop "wrote" print) 'no (print)} case""",
            capture_output=True,
            text=True,
            timeout=10,
            preexec_fn=lambda: resource.setrlimit(resource.RLIMIT_FSIZE, (1024, 1024)),
        )
        if r.stdout != f'{p("big.txt")}: File too large\n':
            fails.append(
                f"a write past the size limit must give File too large, got {r.stdout!r} {r.stderr[-300:]!r} (exit {r.returncode})"
            )
        if open(p("big.txt")).read() != "k" * 2000:
            fails.append(
                f"a failed write must keep the old bytes; big.txt holds {os.path.getsize(p('big.txt'))} bytes"
            )
        if os.geteuid() != 0:
            os.chmod(p("t2.txt"), 0o444)
            r = subprocess.run(
                ["prototype/pile"],
                input=q(p("t2.txt"))
                + """ "x" write {'ok (drop "wrote" print) 'no (print)} case""",
                capture_output=True,
                text=True,
                timeout=10,
            )
            os.chmod(p("t2.txt"), 0o644)
            if (
                r.stdout != f'{p("t2.txt")}: Permission denied\n'
                or open(p("t2.txt")).read() != "rel"
            ):
                fails.append(
                    f"a read-only file must be refused and kept, got {r.stdout!r}"
                )
        left = [
            n
            for n in os.listdir(d) + os.listdir(p("ro")) + os.listdir(p("sub"))
            if n.startswith(".slap")
        ]
        if left:
            fails.append(f"temp files left behind: {left}")
        return not fails, "\n".join(fails)
    finally:
        os.chmod(os.path.join(d, "ro"), 0o755)
        shutil.rmtree(d)


# With a TTY on stdin, slap is a shell: it prints the stack after each line, and a
# line that fails to check or to run is discarded, its bindings and stack changes
# with it. A box may wait on the stack between lines.
def shell():
    import pty

    # (line, the stack after it, or None for a box on top)
    steps = [
        ("1 2 plus", "3"),
        ("dup", "3 3"),
        ("plus 'x let", "(empty)"),
        ("x 1 plus", "7"),
        ('"a" plus', "7"),
        ("0 div", "7"),
        ("5 'y let 1 0 div", "7"),
        ("y", "7"),
        ("(1 plus) 'inc2 let inc2", "8"),
        ("inc2 (0 div) 'bad let bad", "8"),
        ("bad", "8"),
        ("[1 2 3] (0 div) each", "8"),
        ("drop 5 box", None),
        ("1 0 div", None),
        ("free 0 tcp-listen must", "SOCKET"),
        ("tcp-close 1 0 div", "SOCKET"),
        ("tcp-close", "(empty)"),
        ("1 2", "1 2"),
        # a line after an error prints a long list whole
        (
            "drop drop 0 40 range print",
            "[" + " ".join(map(str, range(40))) + "]\n(empty)",
        ),
        # a socket opened and closed on one line is closed at once, or the fds run out
        ("0 (dup 99 lt) (1 plus 0 tcp-listen must tcp-close) while", "99"),
        # a value nested too deep to show is an error, and the shell goes on
        ("drop 0 100000 range 1 'n tag (drop 'c tag) fold", "TOO DEEP"),
        ("drop 1", "1"),
        # nor can a stack nested too deep to copy come back after a later line, so its line fails
        ("0 'n tag 100000 (dict \"k\" rot insert 'd tag) repeat", "1"),
        ("0 'n tag 100000 (dict \"k\" rot insert 'd tag) repeat 'z let 1 0 div", "1"),
        # a closure copies whatever it binds, so the line that drops it frees the deep value
        ("0 'n tag 100000 (dict \"k\" rot insert 'd tag) repeat ('d let (1)) apply", "1 (1)"),
        ("drop", "1"),
        # a type nested too deep to check ends its line, and the next line is checked as any other
        ("(" + "'t tag " * 20 + ") 't1 let", "1"),
        ("(" + "t1 " * 20 + ") 't2 let (" + "t2 " * 20 + ") 't3 let", "1"),
        ("1 t3 t3 t3 t3 'deep let", "1"),
        ("('xs let xs [1 2 3] eq drop xs 2 get must nip) 'third let [1] third", "1"),
        ("2", "1 2"),
    ]
    master, slave = pty.openpty()
    p = subprocess.Popen(
        ["bash", "-c", "ulimit -n 64; exec ./slap"],
        stdin=slave,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    os.close(slave)
    # the last line ends without a newline: ^D sends it, and a second ^D ends the input
    os.write(master, ("\n".join(line for line, _ in steps)).encode() + b"\x04\x04")
    try:
        out, err = p.communicate(timeout=10)
    except subprocess.TimeoutExpired:
        p.kill()
        return False, "no answer within 10 s"
    finally:
        os.close(master)
    out, err = out.decode(), err.decode()
    # a prompt starts a line; "<dict:1> " holds the same two characters
    shown = ("\n" + out).split("\n> ")
    got = [x.rstrip("\n") for x in shown[1:-1]]
    fails = []
    if p.returncode != 0 or shown[0] != "" or shown[-1] != "\n":
        fails.append(
            f"exit {p.returncode}, expected 0 (the last line worked) with a prompt per line and a newline at the end"
        )
    sock = got[14] if len(got) > 14 else ""
    for i, (line, w) in enumerate(steps):
        g = got[i] if i < len(got) else "(nothing)"
        want = "<box>" if w is None else sock if w == "SOCKET" else w
        if (g != want and w != "TOO DEEP") or (w == "SOCKET" and not g.isdigit()):
            fails.append(f"after {line!r} the stack is {g!r}, expected {want!r}")
    # each error names the line as typed, counting discarded lines
    for msg in [
        "<stdin>:5 ",
        "'plus' takes int int",
        "<stdin>:6:3",
        "division by zero",
        "unknown word 'y'",
        "<stdin>:10:",
        "<stdin>:16:",
        "-- ERROR <stdin> -",
        "C stack exhausted printing a deeply nested value",
        "C stack exhausted while copying a deeply nested value",
    ]:
        if msg not in err:
            fails.append(f"stderr lacks {msg!r}")
    if "Bad file descriptor" in err:
        fails.append("a socket closed by a discarded line must stay open")
    master, slave = pty.openpty()
    r = subprocess.run(
        ["./slap", "--profile"], stdin=slave, capture_output=True, text=True, timeout=10
    )
    os.close(slave)
    os.close(master)
    if r.returncode != 1 or "expected a program on stdin" not in r.stderr:
        fails.append(f"--profile on a terminal: exit {r.returncode}, {r.stderr!r}")
    return not fails, "\n".join(fails) + "\nstdout: " + out[-600:] + "\nstderr: " + err[
        -1500:
    ]


# A discarded line's handlers go with it: the line leaves the history the checker reads.
def shell_handlers():
    import pty

    master, slave = pty.openpty()
    os.write(master, b"(drop 1 plus) 'tick on 1 0 div\n\"abc\" (print 1 0 div print) show\n\x04")
    r = subprocess.run(["./slap-sdl", "--headless"], stdin=slave, capture_output=True, text=True, timeout=10)
    os.close(slave)
    os.close(master)
    return r.stdout.startswith('> (empty)\n> "abc"\n'), r.stdout[-600:] + r.stderr[-600:]


# The calendar lists 5 lines on a day, more than the window fits: the event being typed is drawn last,
# and each line ends inside the window, the typed one too when it is wider.
def cal_rows():
    src = harness.cat(*lib("strings", "cbor", "icn", "ufx", "ui").split(), "examples/cal-app.slap", lib("ui-sdl"), "examples/cal-app-sdl.slap")
    row = "s dw ox sub text li 1 plus"
    assert src.count(row) == 1
    src = src.replace(row, "drop s 16 mul plus dh le print swap dup text-width s mul rot plus dw ox sub le print print li 1 plus")
    src = src[: src.rindex("(drop) show")]
    r = subprocess.run(
        ["./slap-sdl", "--headless", os.path.join(SCRATCH, "rows.cbor")],
        input=src + "('tf let tf 1 eq (4 (13 datetime cal-key \"event\" cal-text 13 datetime cal-key) repeat 13 datetime cal-key \"Dentist appointment with Dr. Okonkwo at 3:30, bring forms\" cal-text) () if tf 3 eq (\"test-done\" fail) () if) 'tick on (drop) show\n",
        capture_output=True,
        text=True,
        timeout=10,
    )
    out = r.stdout.split()
    ok = "test-done" in r.stderr and out and "0" not in out and r.stdout.rstrip().endswith('bring forms_"')
    return ok, r.stdout[-300:] + r.stderr[-600:]


# uxn-sdl.slap, headless, with a tick handler that runs after the shell's own.
def uxn_sdl():
    src = harness.cat("examples/uxn.slap", "examples/uxn-sdl.slap")
    # the headless dump would run the ROM for 60 frames first
    assert src.count("isheadless args len nip 0 gt and (") == 1
    src = src.replace("isheadless args len nip 0 gt and (", "0 (")
    src = src[: src.rindex(") show")] + ") 'render let\n(render) "
    paint = "a0 00 05 80 28 37 a0 00 06 80 2a 37 80 41 80 2e 17 00"  # pixel 5,6
    cases = [
        # Enter presses Start and types a 13: the Controller vector ors each key into address 0
        ("enter", "a0 01 07 80 80 37 00 80 00 10 80 83 16 1d 80 00 11 00", "tf 2 eq (13 key-down 130 dev print 0 gm print) () if", "8\n13"),
        # the Controller vector paints between ticks 2 and 3: render's box at tick 3 holds the pixel
        (
            "key",
            "a0 01 07 80 80 37 00 " + paint,
            "tf 2 eq (65 type!) () if"
            " tf 3 eq (RX0-I cell 'a let RY0-I cell 'b let RX1-I cell 'c let RY1-I cell 'd let [a b c d] print) () if",
            "[5 6 5 6]",
        ),
        # the Screen vector counts down from 0x8000, past one tick's 60000 steps, then paints. A key pressed
        # meanwhile runs the Controller vector afterwards, which stores the key at address 0.
        (
            "slow",
            "a0 01 14 80 20 37 a0 01 0d 80 80 37 00 80 83 16 80 00 11 00 a0 80 00 a0 00 01 39 26 1d 20 ff f7 22 " + paint,
            "tf 2 eq (65 type!) () if tf 5 eq (FG-B 1925 plus cell print 0 gm print) () if",
            "1\n65",
        ),
        # a slow Controller vector still reads its key at the end, and the port is 0 after it
        (
            "slow key",
            "a0 01 07 80 80 37 00 a0 40 00 a0 00 01 39 26 1d 20 ff f7 22 80 83 16 80 00 11 00",
            "tf 1 eq (65 type!) () if tf 5 eq (0 gm print 131 dev print) () if",
            "65\n0",
        ),
        # one that prints its key first, then takes its time: a button meanwhile runs it again with no key
        (
            "key then button",
            "a0 01 07 80 80 37 00 80 83 16 80 30 1d 80 18 17 a0 40 00 a0 00 01 39 26 1d 20 ff f7 22 00",
            "tf 1 eq (65 type!) () if tf 2 eq (122 key-down) () if",
            "q0",
        ),
        # a click and two keys inside one slow Screen vector all arrive, in order: the Mouse vector prints
        # its state, the Controller vector its button and key
        (
            "burst",
            "a0 01 1a 80 80 37 a0 01 13 80 90 37 a0 01 27 80 20 37 00 80 96 16 80 18 17 00"
            " 80 82 16 80 18 17 80 83 16 80 18 17 00 a0 40 00 a0 00 01 39 26 1d 20 ff f7 22 00",
            "tf 1 eq (1 click! 0 click! 65 type! 66 type! 122 key-down 122 key-up) () if",
            "\x01\x00\x00A\x00B\x01\x00\x00\x00",
        ),
        # moves that wait join into one, but never into a click: the Mouse vector prints x and its state
        (
            "drag",
            "a0 01 0d 80 90 37 a0 01 20 80 20 37 00 80 93 16 80 30 18 80 18 17 80 96 16 80 30 18 80 18 17 00"
            " a0 40 00 a0 00 01 39 26 1d 20 ff f7 22 00",
            "tf 1 eq (2 0 move! 4 0 move! 6 0 move! 1 click! 8 0 move! 10 0 move!) () if",
            "303151",
        ),
        # a held button repeats, but one repeat at most waits for a slow Controller vector
        (
            "held slow",
            "a0 01 07 80 80 37 00 80 30 80 18 17 a0 40 00 a0 00 01 39 26 1d 20 ff f7 22 00",
            "tf 1 eq (6 (122 key-down) repeat) () if",
            "00",
        ),
        ("held fast", "a0 01 07 80 80 37 00 80 30 80 18 17 00", "tf 1 eq (3 (122 key-down) repeat) () if", "000"),
        # a move after a finished one is its own event
        (
            "hover",
            "a0 01 07 80 90 37 00 80 93 16 80 30 18 80 18 17 80 96 16 80 30 18 80 18 17 00",
            "tf 1 eq (2 0 move! 4 0 move! 1 click!) () if",
            "102021",
        ),
        # Controller/key is 0 again as soon as its vector ends
        ("key ends", "a0 01 07 80 80 37 00 00", "tf 1 eq (65 type! 131 dev print) () if", "0"),
        # a line with no newline still shows
        ("console", "80 68 80 18 17 80 69 80 18 17 00", "", "hi"),
    ]

    def fault(case):
        name, rom, driver, want = case
        rom_path = os.path.join(SCRATCH, f"uxn-{name}.rom")
        with open(rom_path, "wb") as f:
            f.write(bytes.fromhex(rom))
        r = subprocess.run(
            ["./slap-sdl", "--headless", rom_path],
            input=src + f"('tf let {driver} tf 6 eq (\"test-done\" fail) () if) 'tick on show\n",
            capture_output=True,
            text=True,
            timeout=10,
        )
        if r.stdout.strip() != want or "test-done" not in r.stderr:
            return f"{name}: expected {want}, got {r.stdout[-200:]!r} {r.stderr[-400:]}"

    with concurrent.futures.ThreadPoolExecutor() as pool:
        fails = [x for x in pool.map(fault, cases) if x]
    return not fails, "\n".join(fails)


def recv_silent_peer():
    port = random.randint(41000, 49000)
    # The listener never accepts: the backlog completes the connection, so the client waits.
    return timed_slap(
        f'{port} tcp-listen must "127.0.0.1" {port} tcp-connect must 16 tcp-recv'
        ' {\'ok (drop "got data" print) \'no ("no " swap cat print)} case tcp-close tcp-close',
        35,
        '"no timed out after 30 s"',
    )


def send_trickle_peer():
    # A peer that reads 4 KB every 5 s frees room before a blocking send's timeout runs out, so that timeout alone never ends the call.
    # 40 sends of 512 KB overfill the socket buffers. Each send prints how long it took when it gives 'no; the kernel may grow its buffers
    # first, so the run as a whole takes longer than one send.
    srv = socket.create_server(("127.0.0.1", 0))
    port, stop = srv.getsockname()[1], threading.Event()

    def trickle():
        conn, _ = srv.accept()
        with conn:
            while not stop.wait(5):
                conn.recv(4096)

    threading.Thread(target=trickle, daemon=True).start()
    send = "millis swap b tcp-send {'ok (drop swap drop) 'no (print swap millis swap sub print \"stuck\" fail)} case "
    try:
        r = subprocess.run(
            ["./slap"],
            input=f'"x" 19 (dup cat) repeat \'b let "127.0.0.1" {port} tcp-connect must '
            + send * 40
            + "tcp-close",
            capture_output=True,
            text=True,
            timeout=90,
        )
    except subprocess.TimeoutExpired:
        return False, "no answer within 90 s"
    finally:
        stop.set()
        srv.close()
    out = r.stdout.split()
    took = int(out[-1]) if out and out[-1].isdigit() else None
    detail = f"stdout {r.stdout[-200:]!r}, stderr {r.stderr[-200:]!r}"
    return (
        r.returncode != 0
        and '"timed out after 30 s"' in r.stdout
        and took is not None
        and 29000 <= took <= 31000,
        detail,
    )


def tls_drip():
    # A peer that sends one byte of a TLS record every 2 s holds one tcp-recv for 30 s, not until the record ends.
    pile, d = "prototype/pile", os.path.join(SCRATCH, "drip")
    os.mkdir(d)
    cert, key = os.path.join(d, "s.pem"), os.path.join(d, "s.key")
    subprocess.run(
        ["openssl", "req", "-x509", "-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1", "-nodes", "-days", "1",
         "-subj", "/CN=localhost", "-addext", "subjectAltName=DNS:localhost", "-keyout", key, "-out", cert],
        check=True, capture_output=True,
    )
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(cert, key)
    srv = socket.socket()
    srv.bind(("127.0.0.1", 0))
    srv.listen(2)
    stop = threading.Event()

    def drip(conn):
        with ctx.wrap_socket(conn, server_side=True) as t, socket.socket(fileno=os.dup(t.fileno())) as wire:
            try:
                wire.sendall(b"\x17\x03\x03\x40\x00")
                while not stop.wait(2):
                    wire.sendall(b"x")
            except OSError:
                pass

    def serve():
        for _ in range(2):
            threading.Thread(target=drip, args=(srv.accept()[0],), daemon=True).start()

    threading.Thread(target=serve, daemon=True).start()
    code = (
        f"\"localhost\" {srv.getsockname()[1]} tls-connect must millis 'start let"
        " 100 tcp-recv {'ok (drop \"got data\") 'no ()} case print tcp-close millis start sub print"
    )
    runs = [
        subprocess.Popen([b], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=dict(os.environ, SSL_CERT_FILE=cert))
        for b in ("./slap", pile)
    ]
    for r in runs:
        r.stdin.write(code)
        r.stdin.close()
    end, outs = time.time() + 45, []
    for r in runs:
        try:
            r.wait(max(0.1, end - time.time()))
        except subprocess.TimeoutExpired:
            r.kill()
            r.wait()
        outs.append(r.stdout.read())
    stop.set()
    srv.close()
    ok = [re.fullmatch(r'"?timed out after 30 s"?\n(\d+)\n', o) for o in outs]
    return all(m and 29000 <= int(m[1]) <= 32000 for m in ok), f"slap.c {outs[0]!r}, prototype {outs[1]!r}"


def slow_clients():
    # A client that sends a byte every 2 s and never ends its request holds a server of the prototype for 30 s, not for hours.
    pages = os.path.join(SCRATCH, "slow-pages")
    os.mkdir(pages)
    http = b"GET / HTTP/1.0\r\n\r\n"
    servers = [
        ("kv-server", ["kv-server"], os.path.join(SCRATCH, "slow.snap"), b"PING\n", "PONG\n"),
        ("serve", ["http", "serve"], ".", http, "HTTP/1.0 200"),
        ("wiki", ["http", "wiki"], pages, http, "HTTP/1.0 404"),
    ]

    def one(server):
        name, files, place, request, want = server
        port = random.randint(41000, 49000)
        source = os.path.join(SCRATCH, f"slow-{name}.slap")
        with open(source, "w") as f:
            f.write(harness.cat(*(f"prototype/{x}.slap" for x in files)))
        with open(source) as f:
            p = subprocess.Popen(["prototype/pile", str(port), place], stdin=f, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        stop = threading.Event()
        try:
            for _ in range(200):
                try:
                    slow = socket.create_connection(("127.0.0.1", port), timeout=5)
                    break
                except OSError:
                    time.sleep(0.02)

            def trickle():
                try:
                    while not stop.wait(2):
                        slow.sendall(b"a")
                except OSError:
                    pass

            threading.Thread(target=trickle, daemon=True).start()
            time.sleep(0.5)
            start = time.time()
            reply = harness.raw(port, request, timeout=60)
            took = time.time() - start
        finally:
            stop.set()
            harness.kill(p)
        return reply.startswith(want) and 25 < took < 35, f"{name}: {reply[:60]!r} after {took:.1f} s"

    with concurrent.futures.ThreadPoolExecutor() as pool:
        done = list(pool.map(one, servers))
    return all(ok for ok, _ in done), "\n".join(detail for _, detail in done)


def connect_blackhole():
    # Some networks refuse 10.255.255.1 at once; the 'no then names that reason.
    passed, detail = timed_slap(
        '"10.255.255.1" 80 tcp-connect {\'ok (tcp-close "connected" print) \'no ("no " swap cat print)} case',
        15,
    )
    print(f"tcp-connect to 10.255.255.1 got: {detail}", file=sys.stderr)
    return passed, detail


def steps(slow):
    if slow:
        return {
            "tcp-recv on a silent peer gives 'no within 35 s": (recv_silent_peer, None),
            "tcp-send to a peer that reads a trickle gives 'no after 30 s": (
                send_trickle_peer,
                None,
            ),
            "a client that never ends its request holds the prototype's servers for 30 s": (
                slow_clients,
                None,
            ),
            "a TLS peer that drips a record holds tcp-recv for 30 s, in slap.c and the prototype": (
                tls_drip,
                None,
            ),
            "tcp-connect to a blackhole gives 'no within 15 s": (
                connect_blackhole,
                None,
            ),
        }
    euler_files = sorted(
        glob.glob("examples/euler/*.slap"), key=lambda p: int(re.sub(r"\D", "", p))
    )
    missing = SLOW_EULER - {int(re.sub(r"\D", "", p)) for p in euler_files}
    if missing:
        sys.exit(f"suite: SLOW_EULER names problems with no file: {sorted(missing)}")
    pick = [p for p in euler_files if int(re.sub(r"\D", "", p)) not in SLOW_EULER]
    out = {"slap.c compiles with no warnings": (no_warnings, None)}
    for p in pick:
        out[p] = euler(p)
    out.update(
        {
            "expect.slap": (
                f"cat {lib('strings', 'parse')} tests/expect.slap | ./slap hello world {SCRATCH}/fs.bin",
                None,
            ),
            "errors": ("python3 tests/run_errors.py", None),
            "pile prototype": ("python3 prototype/test.py", None),
            "steady memory": (steady, None),
            "chip8 refuses a ROM that leaves the machine": (
                refuses(
                    "examples/chip8.slap",
                    [
                        (
                            "blank 34 0 op2! 17 (cycle) repeat drop",
                            "chip8: 2NNN with a full call stack",
                        ),
                        (
                            "blank 0 238 op2! cycle drop",
                            "chip8: 00EE with an empty call stack",
                        ),
                        (
                            "blank [] 3585 (7 push) repeat 512 load-at drop",
                            "chip8: the bytes to load pass the end of memory, address 4096",
                        ),
                        (
                            "blank [175 255 241 85] 512 load-at 2 run-n drop",
                            "chip8: FX55 passes the end of memory, address 4096",
                        ),
                        (
                            "blank [175 255 240 51] 512 load-at 2 run-n drop",
                            "chip8: FX33 passes the end of memory, address 4096",
                        ),
                        (
                            "blank [175 255 241 101] 512 load-at 2 run-n drop",
                            "chip8: FX65 passes the end of memory, address 4096",
                        ),
                        (
                            "blank [175 255 208 2] 512 load-at 2 run-n drop",
                            "chip8: DXYN passes the end of memory, address 4096",
                        ),
                        (
                            "blank [31 255] 512 load-at 2 run-n drop",
                            "chip8: the PC passes the end of memory, address 4096",
                        ),
                        *[
                            (f"blank {a} {b} op2! cycle drop", f"chip8: unknown opcode 0x{a:02x}{b:02x} at address 0x0200")
                            for a, b in ((0, 255), (1, 224), (80, 17), (128, 8), (144, 17), (224, 0), (240, 255))
                        ],
                    ],
                ),
                None,
            ),
            "write replaces a file whole": (write_replaces, None),
            "shell": (shell, None),
            "profile": (profile, None),
            "a literal that grows the type pool": (big_literal, None),
            "deep closure chain": (
                'echo "(0) 100000 (\'c let (c apply 1 plus)) repeat drop" | ./slap',
                None,
            ),
            "deep value error prints once": (
                "test $(echo \"[] 'n tag 30000 ([] swap push 'n tag) repeat print\" | ./slap 2>&1 | grep -c 'C stack exhausted') -eq 1",
                None,
            ),
            "writers refuse": (
                refuses(
                    lib("strings", "parse", "json", "xml", "rss", "cbor", "gly"),
                    [
                        (
                            """{'width 1 'height 6 'pixels [1 1 1 1 1 1]} gly-encode print""",
                            "gly: gly-encode: the height is not a multiple of 4",
                        ),
                        (
                            """[] {'name "a" 'value 1 je-int} push {'name "a" 'value 2 je-int} push je-obj print""",
                            'json: je-obj: duplicate key "a"',
                        ),
                        (
                            """[] {'name "a" 'value 1 ce-int} push {'name "a" 'value 2 ce-int} push ce-map print""",
                            'cbor: ce-map: duplicate key "a"',
                        ),
                        (
                            """2 ce-bool print""",
                            "cbor: ce-bool: expected 0 or 1, got 2",
                        ),
                        (
                            """"99999" parse-port must print""",
                            "expected a port from 1 to 65535, got 99999",
                        ),
                        (
                            """[104 105 255] 's let s 'str tag ce-value print""",
                            "cbor: ce-str: text is not UTF-8 at byte 2; tag bytes that are not text 'bytes",
                        ),
                        (
                            """"r" [] {'name "x" 'value "1"} push {'name "x" 'value "2"} push [] xe-elem xml-render print""",
                            'xml: duplicate attribute "x" in <r>',
                        ),
                        (
                            """"r" [] {'name "x y" 'value "1"} push [] xe-elem xml-render print""",
                            'xml: attribute name "x y" in <r> is not an XML name',
                        ),
                        (
                            """"" [] [] xe-elem xml-render print""",
                            'xml: element name "" is not an XML name',
                        ),
                        (
                            """"1a" [] [] xe-elem xml-render print""",
                            'xml: element name "1a" is not an XML name',
                        ),
                    ],
                ),
                None,
            ),
            # Inputs errors.slap cannot hold: a NUL byte, a 3 MB literal, a small C stack, an SDL build.
            "NUL byte in the program": (
                "out=$(printf '1 print\\0 2 print\\n' | ./slap 2>&1); test $? -eq 1 && grep -q 'NUL byte at offset 7' <<<\"$out\"",
                None,
            ),
            # A file one byte past the limit, never an endless one: a read without the bound
            # allocates until the disk fills with swap, since macOS ignores ulimit -v.
            # A sparse file costs no disk, and read refuses a regular file past the cap before it reads.
            "read past its cap": (
                f"python3 -c \"open('{SCRATCH}/big.bin', 'wb').truncate(2**30 + 1)\"; out=$(echo '\"{SCRATCH}/big.bin\" read must len nip print' | ./slap 2>&1);"
                " test $? -eq 1 && grep -q 'holds more than 1073741824 bytes' <<<\"$out\"",
                None,
            ),
            "program past 16 MiB": (
                "out=$(head -c 16777217 /dev/zero | tr '\\0' ' ' | ./slap 2>&1); test $? -eq 1 && grep -q 'larger than 16 MiB' <<<\"$out\"",
                None,
            ),
            "a program past the token limit says so briefly": (
                "out=$(python3 -c \"print('1 ' * 70000)\" | ./slap 2>&1); test $? -eq 1 && [[ \"$out\" =~ 'the program has more than '([0-9]+)' tokens; the limit is '([0-9]+)' (TOK_MAX minus '([0-9]+)' for the prelude)' ]] && test ${BASH_REMATCH[1]} -eq ${BASH_REMATCH[2]} && test $((BASH_REMATCH[2] + BASH_REMATCH[3])) -eq 65536 && grep -q 'ERROR <stdin> -' <<<\"$out\" && ! grep -q 'source unavailable' <<<\"$out\" && test ${#out} -lt 1000",
                None,
            ),
            "a plain underflow through a let-bound body gets no let hint": (
                "out=$(printf \"[(1 plus)] first 'f let (f apply) 'g let g\\n\" | ./slap 2>&1); test $? -eq 1 && grep -q 'but the stack has nothing' <<<\"$out\" && ! grep -q 'bound with let' <<<\"$out\"",
                None,
            ),
            "a stack swap of a let-bound body gets no let hint": (
                'out=$(printf "[(1 plus)] first \'f let f swap\\n" | ./slap 2>&1); test $? -eq 1 && grep -q "\'swap\' takes" <<<"$out" && ! grep -q \'bound with let\' <<<"$out"',
                None,
            ),
            "an error's stack dump cuts a long string": (
                "out=$(echo '\"x\" 20 (dup cat) repeat 1 0 div' | ./slap 2>&1); test $? -eq 1 && grep -q '1048376 more bytes' <<<\"$out\" && test ${#out} -lt 2000",
                None,
            ),
            "unreadable stdin": (
                "out=$(./slap < / 2>&1); test $? -eq 1 && grep -q 'cannot read the program' <<<\"$out\"",
                None,
            ),
            # Two dips hold 1.9M slots on the aux stack, so swap has no room to park a run there.
            "swap with a full aux stack": (
                "echo '0 950000 range 0 950000 range ((0 250000 range 0 250000 range swap len nip print len nip print) dip) dip len nip print len nip print' | ./slap",
                lambda out: out == "250000\n250000\n950000\n950000\n",
            ),
            "a byte order mark is named": (
                "for src in 'print' '2' \"'sym\"; do out=$(printf \"1 $src\\xef\\xbb\\xbf 2 print\\n\" | ./slap 2>&1); test $? -eq 1 && grep -qF 'received a byte order mark' <<<\"$out\" || exit 1; done",
                None,
            ),
            "a 3 MB string literal is one value": (
                "python3 -c \"print('\\\"' + 'a' * 3000000 + '\\\" len nip print')\" | ./slap",
                lambda out: out.strip() == "3000000",
            ),
            "small C stack": (
                "(ulimit -s 4096; out=$(python3 -c \"print('[ ' * 20000 + ' ] ' * 20000)\" | ./slap 2>&1); test $? -eq 1 && grep -q 'C stack exhausted' <<<\"$out\")"
                " && (ulimit -s 1024; out=$(echo '1 print' | ./slap 2>&1); test $? -eq 1 && grep -q 'ulimit -s 8192' <<<\"$out\")",
                None,
            ),
            "closed stdout": ("echo '42 print' | ./slap >&-; test $? -eq 1", None),
            "stdout reader quits": (
                "echo '(1) (1 print) while' | ./slap 2>/dev/null | head -1 >/dev/null; test ${PIPESTATUS[1]} -eq 141",
                None,
            ),
            # Under --profile `case` is a primitive that takes its clause record as a value; the record's
            # string literals must be the pushed copy's own, or a second call reads freed memory.
            "profile: a case with a string clause, run three times": (
                """echo "(1 ok {'ok (drop \\"A\\") 'no (drop \\"B\\")} case print) 'f let f f f" | ./slap --profile 2>/dev/null""",
                lambda out: out == '"A"\n"A"\n"A"\n',
            ),
            "stdout write keeps order": (
                """echo '42 print "/dev/stdout" "x" write must drop 43 print' | ./slap""",
                lambda out: out == "42\nx43\n",
            ),
            "wiki": ("python3 tests/run_wiki.py", None),
            "kv": ("python3 tests/run_kv.py", None),
            "feed": ("python3 tests/run_feed.py", None),
            "todo": ("python3 tests/run_todo.py", None),
            "serve": ("python3 tests/run_serve.py", None),
            "feed-app": (
                f"cat {FEED_LIBS} examples/feed-app.slap | ./slap --headless"
                f" && cat {FEED_LIBS} examples/feed-app.slap examples/lib/ui-sdl.slap examples/feed-app-sdl.slap | ./slap --check",
                lambda out: "feed-selftest-ok" in out,
            ),
            "codec": ("python3 tests/run_codec.py", None),
            "a WAV past 64 MiB loads": (big_wav, None),
            # each library's own tests run as it loads; here real files give their recorded pcm
            **{
                f"{fmt}-decode gives the recorded pcm": (
                    decoder_gives(
                        fmt, [p for p in PCM if p.endswith(fmt) and "/chord/" not in p]
                    ),
                    None,
                )
                for fmt in ("flac", "mp3", "wav")
            },
            # midi.slap's tests cannot open a font: it loads from any directory. Here a decoded file
            # plays: middle C on Florestan Pizzicato for half a second, then its release.
            "a MIDI file decodes and renders": (
                f'echo "[0 192 45  0 144 60 100  131 96 128 60 64] md-smf midi-decode must [{{\'channel 0 \'font \\"tests/audio/pizzicato.sf2\\"}}] render-midi must \'pcm at len nip print"'
                f" | cat {lib('strings', 'midi')} - | ./slap",
                lambda o: o.split() == ["94208"],
            ),
            # midi-encode stops a program that built a bad record, and the message names the field
            "midi-encode names the bad field": (
                refuses(
                    lib("strings", "midi"),
                    [
                        (
                            f"{{'format 0 'division 96 'tracks [[{track}]]}} midi-encode print",
                            f"midi-encode: track 0, event {why}",
                        )
                        for track, why in [
                            (
                                "{'tick 5 'status 144 'type 0 'data [60 200]}",
                                "0: 'data holds a byte outside 0-127",
                            ),
                            (
                                "{'tick 5 'status 144 'type 0 'data [60 -1]}",
                                "0: 'data holds a byte outside 0-127",
                            ),
                            (
                                "{'tick 5 'status 240 'type 0 'data [256]}",
                                "0: 'data holds a byte outside 0-255",
                            ),
                            (
                                "{'tick 5 'status 255 'type 0 'data [-1]}",
                                "0: 'data holds a byte outside 0-255",
                            ),
                            (
                                "{'tick 5 'status 192 'type 0 'data [1]} {'tick 3 'status 192 'type 0 'data [1]}",
                                "1: 'tick 3 is before the previous tick 5",
                            ),
                            (
                                "{'tick 0 'status 255 'type 47 'data []} {'tick 0 'status 192 'type 0 'data [1]}",
                                "1: an event follows the end-of-track event",
                            ),
                            (
                                "{'tick 0 'status 255 'type 81 'data [7 161]}",
                                "0: a tempo's 'data holds 2 bytes, not 3",
                            ),
                            (
                                "{'tick 0 'status 255 'type 81 'data [0 0 0]}",
                                "0: a tempo's 'data is 0",
                            ),
                        ]
                    ],
                ),
                None,
            ),
            # 2^58+1 times 500000 wraps at 64 bits to 500000: a silent wrong tempo unless the ratio is bounded
            "midi-stretch refuses a ratio that overflows": (
                refuses(
                    lib("strings", "midi"),
                    [
                        (
                            f"{{'format 0 'division 96 'tracks [[{{'tick 0 'status 255 'type 81 'data [7 161 32]}}]]}} {ratio} midi-stretch print",
                            "midi-stretch: num and den must be 1-1000000; received",
                        )
                        for ratio in ("288230376151711745 1", "1 288230376151711745")
                    ],
                ),
                None,
            ),
            "midi-events refuses a cut event": (
                refuses(
                    lib("strings", "midi"),
                    [
                        (
                            "[0 144 0 60 100 1 2 3] midi-events print",
                            "midi-events: expected a multiple of 5 ints (tick status channel a b an event), got 8",
                        )
                    ],
                ),
                None,
            ),
            # one byte of ROM is enough: the frame count is read before the ROM runs
            "uxn refuses a frame count that is not digits": (
                f"printf '\\0' > {SCRATCH}/brk.rom; out=$(./slap --headless {SCRATCH}/brk.rom 1x < examples/uxn.slap 2>&1); test $? -eq 1 && grep -qF 'uxn: expected a frame count of digits as argument 2, got 1x' <<<\"$out\"",
                None,
            ),
            # a tab and a two-byte character before the error: the caret still sits under div
            "an error's caret sits under its word": (
                """out=$(printf '\\t"é" drop 1 0 div\\n' | ./slap 2>&1); test $? -eq 1 && grep -qxF "$(printf '          \\t             ^^^')" <<<"$out\"""",
                None,
            ),
            # a long line is cut to 200 bytes around the error, here between the two bytes of an é: the lines still match
            "a cut line's caret sits under its word": (
                """out=$({ printf '"'; printf 'é%.0s' {1..150}; printf '" drop 1 0 div \\n'; } | ./slap 2>&1); test $? -eq 1 && python3 -c 'import sys; l = sys.stdin.buffer.read().decode(errors="replace").splitlines(); i = next(i for i, x in enumerate(l) if "^^^" in x); sys.exit(l[i].index("^^^") != l[i-1].index("div"))' <<<"$out\"""",
                None,
            ),
            # The ROM sets a screen vector that draws pixel 0,0, then writes System/state: the vector never runs, so INS is 0
            "uxn stops for good at System/state": (
                f"printf '\\xa0\\x01\\x0c\\x80\\x20\\x37\\x80\\x01\\x80\\x0f\\x17\\x00\\x80\\x01\\x80\\x2e\\x17\\x00' > {SCRATCH}/halt.rom; ./slap --headless {SCRATCH}/halt.rom 2 < examples/uxn.slap",
                lambda out: "INS 0\"" in out and out.split('"UXNDUMP"')[1].split()[0].strip('"[')[0] == "0",
            ),
            # Screen/pixel fills flipped both ways from x = y = 0xffff: the fill ends at the screen's edge
            "uxn clips a flipped fill to the screen": (
                f"printf '\\xa0\\xff\\xff\\x80\\x28\\x37\\xa0\\xff\\xff\\x80\\x2a\\x37\\x80\\xb1\\x80\\x2e\\x17\\x00' > {SCRATCH}/flip.rom; ulimit -t 5; ./slap --headless {SCRATCH}/flip.rom 1 < examples/uxn.slap",
                lambda out: out.split('"UXNDUMP"')[1].count("1") == 320 * 240,
            ),
            # 300 a's, a newline, then "hi" with no newline
            "uxn prints a long console line and an unfinished one": (
                f"{{ printf '\\x80\\x61\\x80\\x18\\x17%.0s' {{1..300}}; printf '\\x80\\x0a\\x80\\x18\\x17\\x80\\x68\\x80\\x18\\x17\\x80\\x69\\x80\\x18\\x17\\x00'; }} > {SCRATCH}/con.rom; ./slap --headless {SCRATCH}/con.rom 1 < examples/uxn.slap",
                lambda out: out.startswith("a" * 300 + '\nhi\n"INS '),
            ),
            # O to Console/write, E to Console/error
            "uxn writes Console/error to stderr": (
                f"printf '\\x80\\x4f\\x80\\x18\\x17\\x80\\x45\\x80\\x19\\x17\\x00' > {SCRATCH}/err.rom; ./slap --headless {SCRATCH}/err.rom 1 < examples/uxn.slap 2>{SCRATCH}/err.txt >{SCRATCH}/out.txt && head -1 {SCRATCH}/out.txt && cat {SCRATCH}/err.txt",
                lambda out: out == "O\nE",
            ),
            # STZ2 at 0xff puts B at 0x00, not over the ROM at 0x100: prints LDZ 00, then LDZ2 ff low byte first
            "uxn wraps LDZ2 and STZ2 inside the zero page": (
                f"printf '\\xa0\\x41\\x42\\x80\\xff\\x31\\x80\\x00\\x10\\x80\\x18\\x17\\x80\\xff\\x30\\x80\\x18\\x17\\x80\\x18\\x17\\x00' > {SCRATCH}/zp.rom; ./slap --headless {SCRATCH}/zp.rom 1 < examples/uxn.slap",
                lambda out: out.startswith("BBA\n"),
            ),
            "an error on a bad byte shows the list whole": (
                """out=$(echo '[1 2 300] "x" swap write' | ./slap 2>&1); test $? -eq 1 && grep -qF '0: [1 2 300]' <<<"$out\"""",
                None,
            ),
            # the free has reached the string when it dies, so the error shows no stack
            "an error while freeing prints no freed value": (
                """out=$(echo "{'a \\"hello\\" \\"world\\" cat 'b 0 'n tag 100000 (dict \\"k\\" rot insert 'd tag) repeat} drop" | ./slap 2>&1); test $? -eq 1 && grep -qF 'while freeing' <<<"$out" && ! grep -qF 'stack (' <<<"$out\"""",
                None,
            ),
            "a flag after the program's arguments is an argument": (
                "echo 'args print' | ./slap x --check --foo",
                lambda out: out == '["x" "--check" "--foo"]\n',
            ),
            "uxn refuses a ROM past the end of memory": (
                f"printf '%65281s' x > {SCRATCH}/long.rom; out=$(./slap --headless {SCRATCH}/long.rom 1 < examples/uxn.slap 2>&1); test $? -eq 1 && grep -qF 'uxn: expected a ROM of at most 65280 bytes' <<<\"$out\"",
                None,
            ),
            "utils": ("python3 tests/run_utils.py", None),
            "lua": ("python3 tests/run_lua.py", None),
        }
    )
    if HAS_SDL:
        out["scratch refuses a file that is not ASCII"] = (
            f"printf 'caf\\xc3\\xa9' > {SCRATCH}/u.txt; out=$(./slap-sdl --headless {SCRATCH}/u.txt < examples/scratch.slap 2>&1); test $? -eq 1 && grep -qF 'u.txt: expected ASCII text, received a byte past 127' <<<\"$out\"",
            None,
        )
        out["the calendar shows the event being typed on a full day"] = (cal_rows, None)
        out["uxn-sdl draws what a key paints and finishes a slow vector"] = (uxn_sdl, None)
        out["the SDL shell drops a discarded line's handlers"] = (shell_handlers, None)
        out["fill-rect clips a huge rect"] = (FILL_RECT, None)
        out["a color outside 0-3 dies"] = (BAD_COLOR, None)
        out["play replaces what plays, and a bad rate or frame dies"] = (PLAY, None)
        out["drawing before show dies"] = (NO_CANVAS, None)
        out["headless runs 'resize 640 480 first, then tick and render"] = (
            HEADLESS,
            None,
        )
    else:
        out["slap-sdl builds"] = (
            "echo 'suite: expected sdl2-config on PATH, received none, so slap-sdl is not built and the SDL demos"
            " only type-check. Fix: brew install sdl2, or nix-shell -p SDL2 pkg-config' >&2; exit 1",
            None,
        )
    for i, code in enumerate(
        re.findall(r"```slap\n(.*?)```", open("readme.md").read(), re.S)
    ):
        out[f"readme slap sample {i}"] = (readme_sample(code), None)
    out["every file the docs name exists"] = (docs_name_files, None)
    out["the docs cite no slap.c line numbers"] = (
        "grep -nE 'slap\\.c:[0-9]' readme.md claude.md; test $? -eq 1",
        None,
    )
    for name in ["icn", "chr", "nmt", "tga", "gly", "ulz"]:
        out[f"lib/{name}"] = (f"./slap < examples/lib/{name}.slap", None)
    for combo in [
        ("icn", "ufx"),
        ("strings", "parse", "json"),
        ("strings", "cbor"),
        ("strings", "midi"),
        ("strings", "http"),
        ("strings", "xml", "rss"),
    ]:
        out["lib/" + "+".join(combo)] = (f"cat {lib(*combo)} | ./slap", None)
    # Each section of scale.slap, up to a blank line, is its own step, so the sections run in parallel.
    line = 1
    for sec in open("tests/scale.slap").read().split("\n\n"):
        if any(s and not s.startswith("--") for s in sec.splitlines()):
            path = os.path.join(SCRATCH, f"scale-{line}.slap")
            with open(path, "w") as f:
                f.write(sec + "\n")
            out[f"tests/scale.slap:{line}"] = (
                f"cat {lib('strings', 'parse', 'json', 'xml', 'rss', 'http', 'cbor', 'midi', 'ulz')} {path} | ./slap",
                None,
            )
        line += sec.count("\n") + 2
    # A demo fills the window, so it reads the canvas size from 'resize. A core file runs its
    # self-test headless before its window shell.
    demos = {
        n: ([f"examples/{n}.slap"], None)
        for n in [
            "ant",
            "dots",
            "fish",
            "flock",
            "fonts",
            "gradient",
            "life",
            "scratch",
            "snake",
        ]
    }
    for n in ["chip8", "maze", "raycast", "uxn", "zoom"]:
        demos[n] = (
            [f"examples/{n}.slap", f"examples/{n}-sdl.slap"],
            lambda o, n=n: f"{n}-selftest-ok" in o,
        )
    for n in ["audio", "book", "cal", "clock", "midi"]:
        demos[f"{n}-app"] = (
            [
                *lib(
                    "strings",
                    "cbor",
                    "icn",
                    "ufx",
                    "ui",
                    *(["midi"] if n == "midi" else []),
                    *(["wav", "flac", "mp3"] if n == "audio" else []),
                ).split(),
                f"examples/{n}-app.slap",
                *lib("ui-sdl").split(),
                f"examples/{n}-app-sdl.slap",
            ],
            lambda o, n=n: f"{n}-selftest-ok" in o,
        )
    # audio-bad: a FLAC with one flipped byte near its end. Its first chunk fails, and the app pauses and shows why.
    demos["audio-bad"] = demos["audio-app"]
    audio_bad = os.path.join(SCRATCH, "audio-bad")
    os.makedirs(audio_bad)
    with open("tests/audio/tone.flac", "rb") as f:
        bad = bytearray(f.read())
    bad[-8] ^= 255
    with open(os.path.join(audio_bad, "a.flac"), "wb") as f:
        f.write(bad)
    # Space at frame 2 starts the stopwatch, so its line shows from then on. In cal, n at frame 2
    # moves a month on from today, and enter, "Hi" and enter add an event, which the file then holds.
    cal_events = os.path.join(SCRATCH, "cal-events.cbor")
    # In book, space at frame 2 turns a page of readme.md, and the state file then names the book.
    book_state = os.path.join(SCRATCH, "book-state.cbor")
    # In audio, j and enter at frame 2 play tests/audio's second track. Headless, play takes nothing
    # and queued stays 0, so each tick ends a track: after the last, audio stops at the first.
    audio_state = os.path.join(SCRATCH, "audio-state.cbor")
    # In midi, b at frame 2 bounces a one-note file in the scratch directory to a WAV beside it, on the
    # font that the command line names and the state file then keeps.
    midi_state = os.path.join(SCRATCH, "midi-state.cbor")
    midi_mid = os.path.join(SCRATCH, "tiny.mid")
    midi_wav = os.path.join(SCRATCH, "tiny.wav")
    track = bytes([0, 192, 45, 0, 144, 60, 100, 131, 96, 128, 60, 64, 0, 255, 47, 0])
    with open(midi_mid, "wb") as f:
        f.write(
            b"MThd"
            + bytes([0, 0, 0, 6, 0, 0, 0, 1, 1, 224])
            + b"MTrk"
            + len(track).to_bytes(4, "big")
            + track
        )
    demo_args = {
        "cal-app": [cal_events],
        "book-app": [book_state, "readme.md"],
        "audio-app": [audio_state, "tests/audio"],
        "audio-bad": [os.path.join(SCRATCH, "audio-bad.cbor"), audio_bad],
        "midi-app": [midi_state, midi_mid, "tests/audio/pizzicato.sf2"],
    }
    probes = {
        "book-app": (
            "test-frame 2 eq (32 test-keydown) () if test-frame 14 eq (dup 'at at 'p at print) () if",
            lambda o: (
                "book-selftest-ok" in o
                and int(o.split()[-1]) > 0
                and b"readme.md" in open(book_state, "rb").read()
            ),
        ),
        "cal-app": (
            "test-frame 2 eq (110 test-keydown) () if test-frame 3 eq (13 test-keydown) () if"
            ' test-frame 4 eq ("Hi" test-text) () if test-frame 6 eq (13 test-keydown) () if'
            " test-frame 14 eq (dup 'shown at 0 get must nip 'm at datetime 'month at sub 12 plus 12 mod print) () if",
            lambda o: (
                "cal-selftest-ok" in o
                and o.split()[-1] == "1"
                and b"Hi" in open(cal_events, "rb").read()
            ),
        ),
        "audio-app": (
            "test-frame 2 eq (106 test-keydown 13 test-keydown dup 'at at print dup 'run at len nip print) () if"
            " test-frame 3 eq (32 test-keydown dup 'run at len nip print) () if"
            " test-frame 4 eq (32 test-keydown dup 'run at len nip print) () if"
            " test-frame 14 eq (dup 'at at print dup 'run at len nip print) () if",
            lambda o: (
                "audio-selftest-ok" in o
                and o.split()[-6:] == ["1", "1", "0", "1", "0", "0"]
                and b"mono48.flac" in open(audio_state, "rb").read()
            ),
        ),
        "audio-bad": (
            "test-frame 2 eq (13 test-keydown) () if"
            " test-frame 14 eq (dup 'err at 0 get must nip print dup 'run at len nip print) () if",
            lambda o: (
                o.split("\n")[-3:-1]
                == ['"a.flac: flac: cut short: 4096 of 4410 frames"', "0"]
            ),
        ),
        "midi-app": (
            "test-frame 2 eq (98 test-keydown) () if test-frame 14 eq (dup 'status at print) () if",
            lambda o: (
                "midi-selftest-ok" in o
                and midi_wav_ok(midi_wav)
                and b"pizzicato.sf2" in open(midi_state, "rb").read()
            ),
        ),
        "clock-app": (
            "test-frame 2 eq (32 test-keydown) () if test-frame 14 eq (dup 'shown at len nip print) () if",
            lambda o: "clock-selftest-ok" in o and o.split()[-1] == "3",
        ),
        # typed text reaches the preview with its shift applied
        "fonts": (
            "test-frame 2 eq (97 test-keydown \"A!\" test-text dup 'txt at 43 drop-n print) () if",
            lambda o: o.split() == ['"A!"'],
        ),
        "scratch": (
            "test-frame 2 eq (97 test-keydown \"A!\" test-text dup 'before at print) () if"
            # a click more than 1000 px from the text puts the cursor at its end
            " test-frame 3 eq (1920 1080 test-resize 1500 1050 test-mousedown \"Q\" test-text dup 'before at print) () if",
            lambda o: o.split() == ['"A!"', '"A!Q"'],
        ),
        # Left does not start a game that heads right, and up then left before a step keeps up
        "snake": (
            "test-frame 1 eq (1073741904 test-keydown dup 'state at print"
            " 1073741906 test-keydown 1073741904 test-keydown dup 'dir at print) () if",
            lambda o: o.split() == ["0", "0"],
        ),
        "life": (LIFE_PROBE, lambda o: o.split() == LIFE_OUT),
        "flock": (FLOCK_PROBE, lambda o: o.split() == FLOCK_OUT),
    }
    for name, (files, ok) in demos.items():
        if not HAS_SDL:
            out[name] = (
                f"cat {' '.join(files)} | ./slap --check"
                + (
                    f" && cat {' '.join(f for f in files if not f.endswith('-sdl.slap'))} | ./slap --headless"
                    if ok
                    else ""
                ),
                ok,
            )
        elif name == "raycast":
            out[name] = (raycast_keys, None)
        elif name in probes:
            probe, pok = probes[name]
            out[name] = (
                headless_demo(files, pok, probe, demo_args.get(name, ())),
                None,
            )
        else:
            out[name] = (headless_demo(files, ok), None)
    # The pool starts steps in this order. The Python scripts and the demos take seconds each, so they go
    # first, and the suite takes about as long as its longest step. run_kv.py takes longest. The demos with
    # a self-test come last in demos and take longest of the demos, so the demos go in reverse.
    first = {
        name: step
        for name, step in out.items()
        if isinstance(step[0], str)
        and step[0].startswith(("python3 prototype/", "python3 tests/run_"))
    } | {name: out[name] for name in reversed(demos)}
    return first | out


def run(name, cmd, ok):
    start = time.time()
    if callable(cmd):
        try:
            passed, detail = cmd()
        except subprocess.TimeoutExpired as e:
            passed, detail = False, f"timed out after {e.timeout} s"
        return name, cmd.__name__, passed, detail, time.time() - start
    try:
        # NOTE: Each step leads its own process group, so a timeout ends every ./slap in it. Alternative:
        # subprocess.run. It kills only bash and leaves a hung ./slap running; its cost is that here
        # Ctrl-C does not reach a step, which then runs to its end.
        p = subprocess.Popen(
            ["bash", "-o", "pipefail", "-c", cmd],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            start_new_session=True,
        )
        out, err = p.communicate(timeout=TIMEOUT)
        passed = p.returncode == 0 and (ok is None or ok(out))
        detail = out[-2000:] + err[-4000:]
    except subprocess.TimeoutExpired:
        os.killpg(p.pid, signal.SIGKILL)
        p.communicate()
        passed, detail = False, f"timed out after {TIMEOUT} s"
    return name, cmd, passed, detail, time.time() - start


# NOTE: The CPU budgets and the audio app's real-time run go here, one at a time, not in the
# suite's pool. child_cpu counts every child of the process, so a parallel step would charge
# its neighbours' CPU, and the real-time run takes 11 s, past the suite's 10 s. Alternative:
# run them in the pool with a CPU clock per child. That costs a wrapper per step.
# Each condition scores 1.0 at the minimum pass. The LIVE ones go to .status.json for make
# status, and only the others decide the exit code.
def push():
    score = {}
    # These finish before the first CPU budget starts, so they may share the pool.
    slow_euler = [f"examples/euler/{n}.slap" for n in sorted(SLOW_EULER)]
    with concurrent.futures.ThreadPoolExecutor() as pool:
        for path, _, passed, detail, _ in pool.map(
            lambda p: run(p, *euler(p)), slow_euler
        ):
            score[f"{path} prints its answer."] = float(passed)
            if not passed:
                print(f"pre-push: {path}: {detail[-500:]}", file=sys.stderr)
    sdl = (
        HAS_SDL
        and subprocess.run(["make", "-s", "slap-sdl"], capture_output=True).returncode
        == 0
    )
    if shutil.which("emcc") and shutil.which("node"):
        made = subprocess.run(["make", "pile-wasm", "FILE=prototype/nodes.slap prototype/json.slap prototype/json-run.slap"], capture_output=True, text=True, timeout=300)
        r = subprocess.run(["node", "json-run.js"], capture_output=True, text=True, timeout=60)
        for kind in ("html", "js", "wasm"):
            if os.path.exists(f"json-run.{kind}"):
                os.remove(f"json-run.{kind}")
        score["The wasm build of the prototype runs json's self-test."] = float(r.stdout == "json-selftest-ok\n")
        if r.stdout != "json-selftest-ok\n":
            print(f"pre-push: wasm: {made.stderr[-500:]} {r.stdout[-300:]!r} {r.stderr[-500:]!r}", file=sys.stderr)
    feed = os.path.join(SCRATCH, "feed.xml")
    with open(feed, "w") as f:
        f.write(harness.big_feed(4100))
    assert os.path.getsize(feed) >= 600_000, os.path.getsize(feed)
    src = harness.cat(
        *lib("strings", "xml", "rss").split(), "examples/feed.slap"
    )
    cpu = harness.child_cpu()
    r = subprocess.run(
        ["./slap", feed], input=src, capture_output=True, text=True, timeout=60
    )
    score["A 600 KB feed renders in under a second of CPU."] = (
        1 / (harness.child_cpu() - cpu)
        if r.stdout.rstrip().endswith("4100 items")
        else 0.0
    )
    if not r.stdout.rstrip().endswith("4100 items"):
        print(
            f"pre-push: feed: expected output that ends '4100 items', got exit {r.returncode}, stdout tail {r.stdout[-200:]!r}, stderr {r.stderr[-500:]!r}",
            file=sys.stderr,
        )
    # Five minutes of 44.1 kHz 24-bit stereo, the widest WAV under ~/Music, through wav.slap.
    wav = os.path.join(SCRATCH, "5min.wav")
    n = 44100 * 300 * 6
    with open(wav, "wb") as f:
        f.write(
            b"RIFF"
            + (n + 36).to_bytes(4, "little")
            + b"WAVEfmt "
            + (16).to_bytes(4, "little")
        )
        f.write(
            bytes([1, 0, 2, 0])
            + (44100).to_bytes(4, "little")
            + (44100 * 6).to_bytes(4, "little")
            + bytes([6, 0, 24, 0])
        )
        f.write(
            b"data"
            + n.to_bytes(4, "little")
            + bytes(range(256)) * (n // 256)
            + bytes(n % 256)
        )
    src = (
        harness.cat(lib("strings"), lib("wav"))
        + f'"{wav}" read must wav-decode must \'pcm at len nip print\n'
    )
    cpu = harness.child_cpu()
    r = subprocess.run(
        ["./slap"], input=src, capture_output=True, text=True, timeout=60
    )
    os.remove(wav)
    ok = r.returncode == 0 and r.stdout.split() == [str(44100 * 300 * 4)]
    score["wav-decode decodes 5 minutes of 24-bit stereo in under 5 s of CPU."] = (
        5 / (harness.child_cpu() - cpu) if ok else 0.0
    )
    if not ok:
        print(
            f"pre-push: wav-decode: expected {44100 * 300 * 4}, got exit {r.returncode}, stdout tail {r.stdout[-200:]!r}, stderr {r.stderr[-500:]!r}",
            file=sys.stderr,
        )
    # The audio app decodes a chunk on a display tick while the speakers play, so flac.slap and
    # mp3.slap must stay well ahead of the speakers on a loaded machine: a quarter of real time.
    # The decode must give its recorded pcm too.
    for fmt in ("flac", "mp3"):
        cpu = harness.child_cpu()
        ok, detail = decoder_gives(fmt, [f"tests/audio/chord/5s.{fmt}"])()
        score[f"{fmt}-decode decodes 5 s of stereo in under 1.25 s of CPU."] = (
            1.25 / (harness.child_cpu() - cpu) if ok else 0.0
        )
        if not ok:
            print(f"pre-push: {fmt}-decode: {detail}", file=sys.stderr)
    # The audio app in real time: SDL's dummy drivers open no window and drain the queue at the
    # rate. A probe tick handler starts the first track, prints the frame, track, run length,
    # queued bytes and whether the decoder is done each tick, and stops the app with fail when the
    # run empties after frame 2: the last track ended, or a track did not open. A fixed frame count
    # cost 25 s, and 136 s under the background QoS of snitch's LaunchAgent, past the timeout.
    # The probe runs after the app's tick, which refills the queue, so a gap rarely shows as an
    # empty queue. The app fills the queue to a second (176400 bytes at 44.1 kHz) before it waits;
    # from then on, while the decoder has audio, a quarter second must stay.
    probe = (
        "('pf let pf 2 eq (play-at) () if dup 'run at len nip 'pr let dup 'at at 'pa let"
        " pr 0 gt (dup 'run at 0 get must nip 'done at) (0) if 'pd let"
        ' pf int-str " " cat pa int-str cat " " cat pr int-str cat " " cat queued int-str cat " " cat pd int-str cat print'
        ' pf 2 gt pr 0 eq and ("probe-done" fail) () if) \'tick on\n'
    )
    app = (
        open("examples/audio-app-sdl.slap")
        .read()
        .replace("(drop) show", probe + "(drop) show")
    )
    src = (
        harness.cat(
            *lib("strings", "cbor", "icn", "ufx", "ui", "wav", "flac", "mp3").split(),
            "examples/audio-app.slap",
            lib("ui-sdl"),
        )
        + app
    )
    state = os.path.join(SCRATCH, "realtime-state.cbor")
    if os.path.exists(state):
        os.remove(state)
    env = dict(
        os.environ,
        SDL_VIDEODRIVER="dummy",
        SDL_AUDIODRIVER="dummy",
        SDL_AUDIO_DRIVER="dummy",
    )
    cmd = ["./slap-sdl", state, "tests/audio/chord"]
    t = time.time()
    try:
        r = (
            subprocess.run(
                cmd, input=src, capture_output=True, text=True, timeout=120, env=env
            )
            if sdl
            else None
        )
    except subprocess.TimeoutExpired as e:
        r = None
        tail = (e.stderr or b"")[-300:].decode(errors="replace")
        print(
            f"pre-push: audio app in real time: {' '.join(cmd)} did not end within {time.time() - t:.0f} s; the probe stops it when the last track ends, about 11 s in. stderr tail {tail!r}",
            file=sys.stderr,
        )
    rows = [
        list(map(int, l.strip('"').split()))
        for l in (r.stdout.splitlines() if r else [])
        if l.startswith('"')
    ]
    gaps, filled = [], set()
    for row in rows:
        if row[2] == 1 and row[3] >= 176400:
            filled.add(row[1])
        if row[2] == 1 and row[4] == 0 and row[1] in filled and row[3] < 44100:
            gaps.append(row)
    played = {row[1] for row in rows if row[2] == 1}
    # a track that never fills plays chunk by chunk, with a gap between each
    rt_ok = r and "probe-done" in r.stderr and played == filled == {0, 1} and not gaps
    score["The audio app plays two tracks with no gap inside either."] = (
        1.0 if rt_ok else 0.0
    )
    if not rt_ok:
        print(
            f"pre-push: audio app in real time: sdl {sdl}, tracks played {sorted(played)}, filled {sorted(filled)}, gaps at {gaps[:3]}, stderr {r.stderr[-300:] if r else ''}",
            file=sys.stderr,
        )
    # The network is outside the suite, so tls-connect meets the system's CA store here. Refusals are
    # tested offline in run_serve.py, so make status depends on one outside host. A failure prints why.
    try:
        r = subprocess.run(
            ["./slap"],
            input=harness.cat(lib("strings"), lib("http"))
            + '"example.com" "/" https-get must \'status at print\n',
            capture_output=True,
            text=True,
            timeout=60,
        )
        https_ok = r.returncode == 0 and r.stdout.splitlines()[-1:] == ["200"]
        if not https_ok:
            print(
                f"pre-push: https check: exit {r.returncode}, stdout tail {r.stdout[-200:]!r}, stderr {r.stderr[-300:]!r}",
                file=sys.stderr,
            )
    except subprocess.TimeoutExpired:
        https_ok = False
        print("pre-push: https check: no answer within 60 s", file=sys.stderr)
    score["https-get fetches https://example.com with status 200."] = (
        1.0 if https_ok else 0.0
    )
    # The feed app end to end: fetch a real https feed, press j and enter, and find the item's id in
    # state.cbor. The driver's tick handler ends the headless run.
    src = harness.cat(
        *FEED_LIBS.split(),
        "examples/feed-app.slap",
        "examples/lib/ui-sdl.slap",
        "examples/feed-app-sdl.slap",
    )
    head = re.sub(r"\bshow\s*\Z", "", src).replace(
        "'keydown on", "'test-keydown let (test-keydown) 'keydown on"
    )
    driver = "('tf let tf 3 eq (106 test-keydown 13 test-keydown) () if tf 6 eq (\"test-done\" fail) () if) 'tick on\nshow\n"
    state = os.path.join(SCRATCH, "feed-state.cbor")
    feed_ok = False
    if HAS_SDL:
        try:
            r = subprocess.run(
                [
                    "./slap-sdl",
                    "--headless",
                    state,
                    "github.com",
                    "/surprisetalk/slap/commits/main.atom",
                ],
                input=head + driver,
                capture_output=True,
                text=True,
                timeout=60,
            )
            feed_ok = (
                "test-done" in r.stderr
                and os.path.exists(state)
                and b"tag:github.com" in open(state, "rb").read()
            )
            if not feed_ok:
                print(
                    f"pre-push: feed app: stderr {r.stderr[-300:]!r}", file=sys.stderr
                )
        except subprocess.TimeoutExpired:
            print("pre-push: feed app: no end within 60 s", file=sys.stderr)
    score["The feed app reads a real https feed and saves a read mark."] = (
        1.0 if feed_ok else 0.0
    )
    rng = random.Random(1)
    vocab = [
        "apple",
        "Apple",
        "banana",
        "cherry",
        "ö",
        "日本",
        "zeta",
        "alpha",
        "beta",
        "gamma",
        "delta",
    ]
    text = "".join(
        " ".join(rng.choice(vocab) for _ in range(rng.randrange(1, 6))) + "\n"
        for _ in range(20000)
    ).encode()
    lines = os.path.join(SCRATCH, "lines.txt")
    with open(lines, "wb") as f:
        f.write(text)
    src = (
        open(lib("strings"), "rb").read()
        + open("examples/utils/sort.slap", "rb").read()
    )
    cpu = harness.child_cpu()
    r = subprocess.run(["./slap", lines], input=src, capture_output=True, timeout=60)
    ok = r.returncode == 0 and r.stdout == b"".join(
        sorted(text.splitlines(keepends=True))
    )
    score["sort.slap sorts 20,000 lines in under a second of CPU."] = (
        1 / (harness.child_cpu() - cpu) if ok else 0.0
    )
    shutil.rmtree(SCRATCH)
    live = {k: score.pop(k) for k in LIVE}
    # In a jj repo git's HEAD is @-, and jj push pushes @-.
    head = subprocess.run(
        ["git", "rev-parse", "HEAD"],
        capture_output=True,
        text=True,
        check=True,
        timeout=10,
    ).stdout.strip()
    with open(".status.json.tmp", "w") as f:
        json.dump({"commit": head, "at": int(time.time()), "score": live}, f)
    os.replace(".status.json.tmp", ".status.json")
    # round alone would print a failing 0.996 as 1.0.
    shown = {
        k: round(v, 2) if v >= 1.0 else min(round(v, 2), 0.99)
        for k, v in (score | live).items()
    }
    print(json.dumps({k: {"0": v} for k, v in shown.items()}, indent=1))
    if min(score.values()) < 1.0:
        sys.exit(1)


# NOTE: A stored grade is stale when it graded a commit other than origin/main, not after a set
# age. A push is the only event that changes the code it grades. Alternative: fail after N days.
# Then make status goes red in each quiet week, with no fault to fix.
def status():
    main = subprocess.run(
        ["git", "rev-parse", "refs/remotes/origin/main"],
        capture_output=True,
        text=True,
        check=True,
        timeout=10,
    ).stdout.strip()
    try:
        with open(".status.json") as f:
            stored = json.load(f)
        got = f"a grade of {stored['commit'][:12]} from {(time.time() - stored['at']) / 3600:.1f} h ago"
    except FileNotFoundError:
        stored, got = {"commit": None}, "no .status.json"
    fresh = stored["commit"] == main
    if not fresh:
        print(
            f"status: expected .status.json to grade origin/main {main[:12]}, received {got}."
            " Fix: jj push, whose .githooks/pre-push stores the grade.",
            file=sys.stderr,
        )
    score = {k: stored["score"][k] if fresh else 0.0 for k in LIVE}
    for k, v in score.items():
        if v < 1.0 and fresh:
            print(
                f"status: {k} failed in the pre-push of {main[:12]}. Fix: python3 tests/suite.py push prints why.",
                file=sys.stderr,
            )
    print(json.dumps({k: {"0": v} for k, v in score.items()}, indent=1))
    if min(score.values()) < 1.0:
        sys.exit(1)


def main():
    if sys.argv[1:] == ["status"]:
        shutil.rmtree(SCRATCH)
        return status()
    if not os.access("./slap", os.X_OK):
        sys.exit("suite: no ./slap binary. Run `make slap` from the repo root.")
    if sys.argv[1:] == ["push"]:
        return push()
    start = time.time()
    todo = steps(slow=sys.argv[1:] == ["slow"])
    failed, slowest = [], ("", 0.0)
    with concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as pool:
        for name, cmd, passed, detail, dur in pool.map(
            lambda kv: run(kv[0], *kv[1]), todo.items()
        ):
            slowest = max(slowest, (name, dur), key=lambda t: t[1])
            if not passed:
                failed.append(name)
                print(
                    f"FAIL {name} ({dur:.1f} s)\n  $ {cmd}\n" + detail.rstrip(),
                    file=sys.stderr,
                )
    took = time.time() - start
    shutil.rmtree(SCRATCH)
    if failed:
        sys.exit(
            f"suite: {len(failed)} of {len(todo)} failed in {took:.1f} s: {', '.join(failed)}"
        )
    # NOTE: make test fails past 10 s, so the pre-commit hook holds the limit. Alternative: a
    # status condition. It ran the whole suite each hour to time it.
    if not sys.argv[1:] and took > 10:
        sys.exit(
            f"suite: expected make test to pass within 10 s, received {took:.1f} s (slowest: {slowest[0]} {slowest[1]:.1f} s)."
            " Fix: speed up the slowest step, or move it to push() for .githooks/pre-push."
        )
    print(
        f"suite: {len(todo)} checks passed in {took:.1f} s (slowest: {slowest[0]} {slowest[1]:.1f} s)"
    )


if __name__ == "__main__":
    main()
