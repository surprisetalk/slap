#!/usr/bin/env python3
"""Run every check in parallel. `suite.py` is `make test`, `suite.py slow` is
`make test-slow`, `suite.py push` is `.githooks/pre-push`, and `suite.py status`
is `make status`."""

import concurrent.futures, glob, hashlib, json, os, random, re, resource, shutil, signal, socket, ssl, subprocess, sys, tempfile, threading, time

sys.path.insert(0, os.path.dirname(__file__))
import harness

TIMEOUT = 60
SCRATCH = tempfile.mkdtemp(prefix="slap-suite-")
HAS_SDL = shutil.which("sdl2-config") is not None
LIVE = [
    "https-get fetches https://example.com with status 200.",
    "The feed app reads a real https feed and saves a read mark.",
]


# A sample of the readme. What follows each --> is a line that it prints. From a line that starts with "-- line" on, the rest is
# the error that it ends in. A sample with a window or a socket is only checked.
def sample(code):
    code, *error = re.split(r"(?m)^(?=-- line \d)", code, maxsplit=1)
    only = re.search(r"\b(event|events|rect|play|connect|connect-tls|listen|accept|recv|send|close)\b", re.sub(r"--.*", "", code)) and not error
    r = subprocess.run(["./slap", *(["--check"] if only else [])], input=code, capture_output=True, text=True, timeout=TIMEOUT)
    if error:
        return (r.returncode, r.stderr.strip()) == (1, error[0].strip()), f"{code}wanted the error\n{error[0]}\ngot exit {r.returncode}\n{r.stderr}"
    want = "type check passed\n" if only else "".join(l + "\n" for l in re.findall(r"--> ?(.*)", code))
    return r.returncode == 0 and (r.stderr if only else r.stdout) == want, f"{code}printed\n{r.stdout}{r.stderr}"


# The names that a file defines outside of all brackets
def defined(src):
    depth, names = 0, set()
    for m in re.finditer(r"""--[^\n]*|"(?:\\.|[^"\\])*"|[(\[{]|[)\]}]|'(\S+) let\b|(?<![^\s()\[\]{}])=([^\s()\[\]{}"=]+)""", src):
        depth += (m[0] in "([{") - (m[0] in ")]}")
        if (m[1] or m[2]) and not depth:
            names.add(m[1] or m[2])
    return names


# The readme names each word of the language, each word that has a type there takes and gives what it says, and the
# docs name only files that exist
def docs():
    readme, src = open("readme.md").read(), open("slap.c").read()
    prose = re.sub(r"```.*?```", "", readme, flags=re.S)
    lines = re.findall(r'^ *"(.*)"', src[src.index("PRELUDE =") : src.index(";\nstatic void loops")], re.M)
    prims = re.findall(r'X\(\w+, "([^"]+)"', src[src.index("#define WORDS(X)") : src.index("static const char *words[]")])
    words = defined("\n".join(lines).replace(r"\n", "").replace(r"\"", '"')) | set(prims)
    missing = sorted(words - set(w for c in re.findall(r"`([^`\n]+)`", prose) for w in c.split()))
    typed = [(w, t) for ws, t in re.findall(r"^\| ((?:`[^`]+` ?)+)\| `(\[.*?\] \[.*\])` \|", prose, re.M) for w in re.findall(r"`([^`]+)`", ws)]
    code = "".join(f"'typed-{w} {t} effect ({w}) 'typed-{w} let\n" for w, t in typed)
    r = subprocess.run(["./slap", "--check"], input=code, capture_output=True, text=True, timeout=TIMEOUT)
    paths = set(re.findall(r"\b(?:examples|tests|fonts|assets|vendor)/[\w./-]*\w\.\w+", readme + open("claude.md").read()))
    gone = sorted(p for p in paths if not os.path.exists(p))
    ok = len(words) >= 100 and len(typed) > 50 and not missing and not gone and r.returncode == 0
    return ok, f"the readme names no word {missing}, of {len(words)}; the docs name files that do not exist: {gone}; its {len(typed)} types: {r.stderr}"


def timed_slap(src, limit, want="no "):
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
                f'{q(path)} "{text}" write (fail) else drop'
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
            ["./slap"],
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
            ["./slap"],
            input=q(p("big.txt"))
            + """ pile (3000 (drop 107 itob push) for) build write {'ok (drop "wrote" print) 'no (print)} case""",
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
                ["./slap"],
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


def recv_silent_peer():
    port = random.randint(41000, 49000)
    # The listener never accepts: the backlog completes the connection, so the client waits.
    return timed_slap(
        f'{port} listen (fail) else "127.0.0.1" {port} connect (fail) else 16 recv'
        ' {\'ok (drop "got data") \'no ("no " swap cat)} case say close close',
        35,
        "no timed out after 30 s",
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
    code = (
        f'pile (524288 (drop 120 itob push) for) build \'b let "127.0.0.1" {port} connect (fail) else 0 (dup 40 lt) (inc \'i let'
        " millis 'start let b send {'ok (drop) 'no (say millis start sub print \"stuck\" fail)} case i) while drop close"
    )
    try:
        r = subprocess.run(["./slap"], input=code, capture_output=True, text=True, timeout=90)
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
        and "timed out after 30 s" in r.stdout
        and took is not None
        and 29000 <= took <= 31000,
        detail,
    )


def tls_drip():
    # A peer that sends one byte of a TLS record every 2 s holds one recv for 30 s, not until the record ends.
    d = os.path.join(SCRATCH, "drip")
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
    srv.listen(1)
    stop = threading.Event()

    def drip(conn):
        with ctx.wrap_socket(conn, server_side=True) as t, socket.socket(fileno=os.dup(t.fileno())) as wire:
            try:
                wire.sendall(b"\x17\x03\x03\x40\x00")
                while not stop.wait(2):
                    wire.sendall(b"x")
            except OSError:
                pass

    threading.Thread(target=lambda: drip(srv.accept()[0]), daemon=True).start()
    code = (
        f"\"localhost\" {srv.getsockname()[1]} connect-tls (fail) else millis 'start let"
        " 100 recv {'ok (drop \"got data\") 'no ()} case print close millis start sub print"
    )
    try:
        r = subprocess.run(["./slap"], input=code, capture_output=True, text=True, timeout=45, env=dict(os.environ, SSL_CERT_FILE=cert))
    finally:
        stop.set()
        srv.close()
    m = re.fullmatch(r"timed out after 30 s\n(\d+)\n", r.stdout)
    return bool(m and 29000 <= int(m[1]) <= 32000), r.stdout + r.stderr


def slow_clients():
    # A client that sends a byte every 2 s and never ends its request holds a server for 30 s, not for hours.
    pages = os.path.join(SCRATCH, "slow-pages")
    os.mkdir(pages)
    http = b"GET / HTTP/1.0\r\n\r\n"
    servers = [
        ("kv-server", "kv-server", os.path.join(SCRATCH, "slow.snap"), b"PING\n", "PONG\n"),
        ("serve", "serve", ".", http, "HTTP/1.0 200"),
        ("wiki", "wiki", pages, http, "HTTP/1.0 404"),
    ]

    def one(server):
        name, files, place, request, want = server
        port = random.randint(41000, 49000)
        source = os.path.join(SCRATCH, f"slow-{name}.slap")
        with open(source, "w") as f:
            f.write(harness.source(files))
        with open(source) as f:
            p = subprocess.Popen(["./slap", str(port), place], stdin=f, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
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
        '"10.255.255.1" 80 connect {\'ok (close "connected") \'no ("no " swap cat)} case say',
        15,
    )
    print(f"connect to 10.255.255.1 got: {detail}", file=sys.stderr)
    return passed, detail


# One of the tests/run_*.py, which prints what failed and exits 1
def script(name):
    def check():
        # NOTE: Each script leads its own process group, so a timeout ends every ./slap in it. Alternative: subprocess.run. It
        # leaves a hung ./slap running. The cost is that Ctrl-C does not reach a script, which then runs to its end.
        p = subprocess.Popen([sys.executable, f"tests/{name}.py"], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, start_new_session=True)
        try:
            out, _ = p.communicate(timeout=TIMEOUT)
        except subprocess.TimeoutExpired:
            os.killpg(p.pid, signal.SIGKILL)
            p.communicate()
            return False, f"timed out after {TIMEOUT} s"
        return p.returncode == 0, out[-6000:]

    return check


# A second of silence on SDL's dummy driver, which drains at the rate and makes no sound
def queue_clears():
    if not HAS_SDL:
        return True, ""
    code = '44100 pile (176400 (drop 0 itob push) for) build play queued 100000 gt print 44100 "" play queued print'
    env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy", SDL_AUDIO_DRIVER="dummy")
    r = subprocess.run(["./slap-sdl"], input=code, capture_output=True, text=True, timeout=TIMEOUT, env=env)
    return r.returncode == 0 and r.stdout == "true\n0\n", r.stdout + r.stderr[-2000:]


def steps(slow):
    if slow:
        return {
            "recv on a silent peer gives 'no within 35 s": recv_silent_peer,
            "send to a peer that reads a trickle gives 'no after 30 s": send_trickle_peer,
            "a client that never ends its request holds a server for 30 s": slow_clients,
            "a TLS peer that drips a record holds recv for 30 s": tls_drip,
            "connect to a blackhole gives 'no within 15 s": connect_blackhole,
        }
    # run_slap.py goes first, since it takes the longest
    out = {n: script(n) for n in ["run_slap", *sorted(os.path.basename(p)[:-3] for p in glob.glob("tests/run_*.py") if p != "tests/run_slap.py")]}
    out["write replaces a file whole"] = write_replaces
    out["the docs name each word, and only files that exist"] = docs
    for i, code in enumerate(re.findall(r"```slap\n(.*?)```", open("readme.md").read(), re.S)):
        out[f"readme sample {i}"] = lambda code=code: sample(code)
    out["play fills SDL's queue, and an empty text clears it"] = queue_clears
    if not HAS_SDL:
        out["slap-sdl builds"] = lambda: (False, "expected sdl2-config on PATH, received none, so slap-sdl is not built. Fix: brew install sdl2, or nix-shell -p SDL2 pkg-config")
    return out


# NOTE: The CPU budgets and the audio app's real-time run go here, one at a time, not in the
# suite's pool. child_cpu counts every child of the process, so a parallel step would charge
# its neighbours' CPU, and the real-time run takes 11 s, past the suite's 10 s. Alternative:
# run them in the pool with a CPU clock per child. That costs a wrapper per step.
# Each condition scores 1.0 at the minimum pass. The LIVE ones go to .status.json for make
# status, and only the others decide the exit code.
# The audio app in real time. SDL's dummy drivers open no window and take the audio at its rate. The probe sees each event before
# the app does. It presses enter on frame 2, prints the frame, the track, whether it plays, the bytes queued and whether the decoder
# is done on each frame, and stops the app once nothing plays. A track that decodes too slowly plays chunk by chunk, so the queue
# must reach three quarters of a second, and from then on, while the decoder has audio, never fall under a quarter.
def audio_in_time():
    probe = (
        "('ev let 'at of 'a let 'playing of 'p let 'done of 'd let ev {'tick ('f let"
        ' f int-str " " cat a int-str cat " " cat p ("1") ("0") if cat " " cat queued int-str cat " " cat d ("1") ("0") if cat print'
        " f 2 gt p not and (\"probe-done\" fail) when f 2 eq (13 'keydown tag) (f 'tick tag) if) '_ (ev)} case) 'probe let\n"
    )
    src = harness.source("audio-app")
    for part, other in (("'session [player] [player]\n", probe + "'session [player] [player]\n"), ("event {'ok (file react", "event {'ok (probe file react")):
        assert src.count(part) == 1, part
        src = src.replace(part, other)
    cmd = ["./slap-sdl", os.path.join(SCRATCH, "realtime.cbor"), "tests/audio/chord"]
    env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy", SDL_AUDIO_DRIVER="dummy")
    try:
        r = subprocess.run(cmd, input=src, capture_output=True, text=True, timeout=120, env=env)
    except subprocess.TimeoutExpired as e:
        return False, f"{' '.join(cmd)} did not end within 120 s; the probe stops it when the last track ends, about 11 s in. stderr {(e.stderr or b'')[-300:]!r}"
    rows = [list(map(int, l.split())) for l in r.stdout.splitlines()]
    gaps, filled = [], set()
    for row in rows:
        _, track, plays, queued, done = row
        if plays and queued >= 132300:
            filled.add(track)
        if plays and not done and track in filled and queued < 44100:
            gaps.append(row)
    played = {row[1] for row in rows if row[2]}
    ok = "probe-done" in r.stderr and played == filled == {0, 1} and not gaps
    return ok, f"tracks played {sorted(played)}, filled {sorted(filled)}, gaps at {gaps[:3]}, exit {r.returncode}, stderr {r.stderr[-300:]!r}"


def push():
    score = {}

    def grade(name, value, detail):
        score[name] = value
        if value < 1.0:
            print(f"pre-push: {name}: {detail}", file=sys.stderr)

    # A budget: the program's CPU time against the most it may take, once its output is right.
    def budget(name, most, cmd, src, right):
        cpu = harness.child_cpu()
        r = subprocess.run(cmd, input=src.encode(), capture_output=True, timeout=60)
        took = harness.child_cpu() - cpu
        ok = r.returncode == 0 and right(r.stdout)
        grade(name, most / took if ok else 0.0, f"{took:.2f} s, exit {r.returncode}, stdout ends {r.stdout[-200:]!r}, stderr {r.stderr[-500:]!r}")

    wasm = "The wasm build runs json's self-test."
    if not (shutil.which("emcc") and shutil.which("node")):
        grade(wasm, 0.0, "expected emcc and node on PATH, and one is not there. Fix: brew install emscripten node")
    else:
        made = subprocess.run(["make", "slap-wasm", "FILE=examples/json-run.slap"], capture_output=True, text=True, timeout=300)
        r = subprocess.run(["node", "json-run.js"], capture_output=True, text=True, timeout=60)
        for kind in ("html", "js", "wasm"):
            if os.path.exists(f"json-run.{kind}"):
                os.remove(f"json-run.{kind}")
        grade(wasm, float(r.stdout == "json-selftest-ok\n"), f"{made.stderr[-500:]} {r.stdout[-300:]!r} {r.stderr[-500:]!r}")
    feed = os.path.join(SCRATCH, "feed.xml")
    with open(feed, "w") as f:
        f.write(harness.big_feed(4100))
    assert os.path.getsize(feed) >= 600_000, os.path.getsize(feed)
    budget("A 600 KB feed renders in under a quarter second of CPU.", 0.25, ["./slap", feed], harness.source("feed"), lambda out: out.rstrip().endswith(b"4100 items"))
    # Five minutes of 44.1 kHz 24-bit stereo, the widest WAV under ~/Music.
    wav = os.path.join(SCRATCH, "5min.wav")
    n = 44100 * 300 * 6
    with open(wav, "wb") as f:
        f.write(b"RIFF" + (n + 36).to_bytes(4, "little") + b"WAVEfmt " + (16).to_bytes(4, "little") + bytes([1, 0, 2, 0]))
        f.write((44100).to_bytes(4, "little") + (44100 * 6).to_bytes(4, "little") + bytes([6, 0, 24, 0]) + b"data" + n.to_bytes(4, "little") + bytes(range(256)) * (n // 256) + bytes(n % 256))
    budget("wav-decode decodes 5 minutes of 24-bit stereo in under 3 s of CPU.", 3, ["./slap"], harness.source("wav") + f'"{wav}" read (fail) else wav-decode (fail) else \'pcm at len print\n', lambda out: out.split() == [b"52920000"])
    os.remove(wav)
    # The audio app decodes a chunk on a tick while the speakers play, so flac.slap and mp3.slap must stay well ahead of the
    # speakers on a loaded machine: a quarter of real time.
    for fmt in ("flac", "mp3"):
        path = f"tests/audio/chord/5s.{fmt}"
        budget(f"{fmt}-decode decodes 5 s of stereo in under 1.25 s of CPU.", 1.25, ["./slap", path], harness.source(f"{fmt}-run"), lambda out: (len(out), hashlib.sha256(out).hexdigest()) == harness.PCM[path])
    # Two notes 26 minutes apart: the sound and its WAV, 276 MB each, need a stack of their own. A tempo of 2 s a beat, one tick a beat.
    song, font = os.path.join(SCRATCH, "long.mid"), "tests/audio/pizzicato.sf2"
    track = bytes.fromhex("00c02d" "00ff51031e8480" "00903c40" "01803c00" "860c903c40" "01803c00" "00ff2f00")
    with open(song, "wb") as f:
        f.write(b"MThd" + bytes([0, 0, 0, 6, 0, 0, 0, 1, 0, 1]) + b"MTrk" + len(track).to_bytes(4, "big") + track)
    budget("The midi app writes the WAV of 26 minutes of music in under 6 s of CPU.", 6, ["./slap", "--headless", os.path.join(SCRATCH, "long.cbor"), song, font], harness.source("midi-app-words") + "MID SF2 bounce print\n", lambda out: out.endswith(b"/long.wav | 26:04\n") and os.path.getsize(os.path.join(SCRATCH, "long.wav")) > 270_000_000)
    budget("The largest program, decker-sdl.slap, compiles in under 0.4 s of CPU.", 0.4, ["./slap", "--check", "--run", "examples/decker-sdl.slap"], "", lambda out: True)
    # slap.slap counts the calls of words, as slap does, and not the clauses and loops inside of them
    deep = os.path.join(SCRATCH, "deep.slap")
    with open(deep, "w") as f:
        f.write("'terminal platform 'sumto [int] [int] (=n n 0 eq (0) (n 1 sub sumto n add) if) effect def 600000 sumto print\n")
    budget("slap.slap runs a word that calls itself 600,000 deep in under 4 s of CPU.", 4, ["./slap", deep], harness.source("slap"), lambda out: out == b"180000300000\n")
    rng = random.Random(1)
    vocab = ["apple", "Apple", "banana", "cherry", "ö", "日本", "zeta", "alpha", "beta", "gamma", "delta"]
    text = "".join(" ".join(rng.choice(vocab) for _ in range(rng.randrange(1, 6))) + "\n" for _ in range(20000)).encode()
    lines = os.path.join(SCRATCH, "lines.txt")
    with open(lines, "wb") as f:
        f.write(text)
    budget("sort.slap sorts 20,000 lines in under a quarter second of CPU.", 0.25, ["./slap", lines], harness.source("utils/sort"), lambda out: out == b"".join(sorted(text.splitlines(keepends=True))))
    r = subprocess.run([sys.executable, "tests/checker-refs.py", "0"], capture_output=True, text=True, timeout=300)
    grade("checker.slap takes and refuses what slap does, in the same words.", float(r.returncode == 0), (r.stdout + r.stderr)[-1500:])
    r = subprocess.run([sys.executable, "tests/asm-refs.py"], capture_output=True, text=True, timeout=300)
    grade("The assemblers and llvm.slap agree with LLVM.", float(r.returncode == 0), (r.stdout + r.stderr)[-1500:])
    r = subprocess.run([sys.executable, "tests/compiler-refs.py", "0"], capture_output=True, text=True, timeout=300)
    grade("A compiled program does what slap does, and the compiler compiles itself.", float(r.returncode == 0), (r.stdout + r.stderr)[-1500:])
    sdl = HAS_SDL and subprocess.run(["make", "-s", "slap-sdl"], capture_output=True).returncode == 0
    ok, detail = audio_in_time() if sdl else (False, "no SDL2 on this machine")
    grade("The audio app plays two tracks with no gap inside either.", float(ok), detail)
    # The network is outside the suite, so connect-tls meets the system's CA store here. Refusals are
    # tested offline in run_serve.py, so make status depends on one outside host. A failure prints why.
    try:
        r = subprocess.run(["./slap"], input=harness.source("http") + '"example.com" "/" https-get (fail) else \'status at print\n', capture_output=True, text=True, timeout=60)
        grade(LIVE[0], float((r.returncode, r.stdout) == (0, "200\n")), f"exit {r.returncode}, stdout {r.stdout[-200:]!r}, stderr {r.stderr[-300:]!r}")
    except subprocess.TimeoutExpired:
        grade(LIVE[0], 0.0, "no answer within 60 s")
    # The feed app end to end: it fetches a real https feed, the driver presses j and enter, and the item's id is in its state file.
    state = os.path.join(SCRATCH, "feed-state.cbor")
    part, keys = "(react) events", "('ev let ev {'tick ('f let {(f 3 eq) (106 'keydown tag) (f 4 eq) (13 'keydown tag) (f 6 eq) (\"test-done\" fail) (ev)} if) '_ (ev)} case react) events"
    src = harness.source("feed-app")
    assert src.count(part) == 1
    try:
        r = subprocess.run(["./slap", "--headless", state, "github.com", "/surprisetalk/slap/commits/main.atom"], input=src.replace(part, keys), capture_output=True, text=True, timeout=60)
        ok = "test-done" in r.stderr and os.path.exists(state) and b"tag:github.com" in open(state, "rb").read()
        grade(LIVE[1], float(ok), f"exit {r.returncode}, stderr {r.stderr[-300:]!r}")
    except subprocess.TimeoutExpired:
        grade(LIVE[1], 0.0, "no end within 60 s")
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

    def run(step):
        name, check = step
        began = time.time()
        try:
            passed, detail = check()
        except subprocess.TimeoutExpired as e:
            passed, detail = False, f"timed out after {e.timeout} s"
        return name, passed, detail, time.time() - began

    with concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as pool:
        done = list(pool.map(run, steps(slow=sys.argv[1:] == ["slow"]).items()))
    took = time.time() - start
    shutil.rmtree(SCRATCH)
    failed = [name for name, passed, _, _ in done if not passed]
    for name, passed, detail, dur in done:
        if not passed:
            print(f"FAIL {name} ({dur:.1f} s)\n{detail.rstrip()}", file=sys.stderr)
    if failed:
        sys.exit(f"suite: {len(failed)} of {len(done)} failed in {took:.1f} s: {', '.join(failed)}")
    name, _, _, dur = max(done, key=lambda d: d[3])
    # NOTE: make test fails past 10 s, so the pre-commit hook holds the limit. Alternative: a
    # status condition. It ran the whole suite each hour to time it.
    if not sys.argv[1:] and took > 10:
        sys.exit(
            f"suite: expected make test to pass within 10 s, received {took:.1f} s (slowest: {name} {dur:.1f} s)."
            " Fix: speed up the slowest step, or move it to push() for .githooks/pre-push."
        )
    print(f"suite: {len(done)} checks passed in {took:.1f} s (slowest: {name} {dur:.1f} s)")


if __name__ == "__main__":
    main()
