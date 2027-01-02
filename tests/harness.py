"""Shared helpers for the tests/run_*.py integration test runners."""

import os, re, resource, socket, struct, subprocess, sys, time

# The words of each platform, as slap.c lists them
with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "slap.c")) as _f:
    PLATFORMS = {n: set(w.split()) for n, w in re.findall(r'\{ "([a-z]+)", "([a-z -]+)" \}', _f.read().split("*platforms[][2] =")[1].split(";")[0])}


def platforms_of(code):
    """The platforms whose words a program uses, as its text says them. A name in a comment, a text or a symbol does not count."""
    words = set(re.findall(r"[^\s()\[\]{}]+", re.sub(r'"(?:\\.|[^"\\])*"|--[^\n]*', " ", code)))
    return [n for n, w in PLATFORMS.items() if words & w]


def given(code):
    """A snippet with its platforms before its first word, so the lines of its errors stay. Asking twice is no error."""
    first, rest = re.match(r"(?s)(#![^\n]*\n)?(.*)", code).groups()
    return (first or "") + "".join(f"'{n} platform " for n in platforms_of(rest)) + rest


# NOTE: A program that a test hands over on stdin gets the platforms that it lacks, as each of some thousand snippets would say them alike.
# Alternative: write them in each. What a file must say is tested where a test runs the file itself. bare=True hands a text over as it is.
_run = subprocess.run
def run(cmd, *a, bare=False, **k):
    code = k.get("input")
    if code and not bare and os.path.basename(cmd[0]).startswith("slap"):
        k["input"] = given(code) if isinstance(code, str) else given(code.decode("latin1")).encode("latin1")
    return _run(cmd, *a, **k)
subprocess.run = run

# NOTE: But for one with a preexec_fn or pass_fds, no run closes the files of this process, so Python starts it with posix_spawn, unless it has a cwd or no path. Alternative: the default, which forks all of Python
# for each of some thousand runs and takes twice as long. Nothing leaks: a file or a socket that Python opens is not inherited (PEP 446).
_popen = subprocess.Popen.__init__
subprocess.Popen.__init__ = lambda self, *a, **k: _popen(self, *a, **{"close_fds": bool(k.get("preexec_fn") or k.get("pass_fds")), **k})

BIN = "./slap"


def die(prefix, msg):
    print(f"{prefix}: {msg}", file=sys.stderr)
    sys.exit(1)


def make_check(prefix, tail=lambda: ""):
    count = [0]

    def check(name, cond, detail=""):
        if not cond:
            die(prefix, f"{name} FAILED {detail}{tail()}")
        count[0] += 1

    return check, count


def child_cpu():
    # RUSAGE_CHILDREN counts a child only after it is reaped, so a caller reads it
    # before it starts a child and again after the wait.
    r = resource.getrusage(resource.RUSAGE_CHILDREN)
    return r.ru_utime + r.ru_stime


def boot(prefix, argv, src, port, preexec_fn=None):
    """Popen BIN with argv, feed it src on stdin, wait until it accepts
    connections on port. Dies if it exits early or never starts listening."""
    p = subprocess.Popen(
        [BIN, *argv],
        stdin=subprocess.PIPE,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.PIPE,
        text=True,
        preexec_fn=preexec_fn,
    )
    p.stdin.write(src)
    p.stdin.close()
    for _ in range(500):
        if p.poll() is not None:
            die(prefix, f"server exited early:\n{p.stderr.read()}")
        try:
            socket.create_connection(("127.0.0.1", port), timeout=0.2).close()
            return p
        except OSError:
            time.sleep(0.01)
    kill(p)
    die(
        prefix,
        f"server still not listening on port {port} after 500 tries 0.01 s apart",
    )


def kill(p):
    p.terminate()
    try:
        p.wait(5)
    except subprocess.TimeoutExpired:
        p.kill()
        # reaped, so child_cpu counts what it used
        p.wait(5)


def raw(port, payload, timeout=5, half_close=False, decode=True):
    # the server may close mid-conversation (oversize requests, panics), which
    # the kernel surfaces as RST; report whatever arrived before the reset
    s = socket.create_connection(("127.0.0.1", port), timeout=timeout)
    out = b""
    try:
        s.sendall(payload)
        if half_close:
            s.shutdown(socket.SHUT_WR)
        while True:
            c = s.recv(65536)
            if not c:
                break
            out += c
    except (ConnectionResetError, BrokenPipeError):
        pass
    finally:
        s.close()
    return out.decode(errors="replace") if decode else out


def rst(s):
    """Close s with SO_LINGER 0, so the peer gets a reset."""
    s.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
    s.close()


def reset(port):
    """Send part of a line, wait until an idle server is blocked reading it,
    then reset: its recv fails with "Connection reset by peer"."""
    s = socket.create_connection(("127.0.0.1", port), timeout=5)
    s.sendall(b"GET /")
    time.sleep(0.3)
    rst(s)


def reset_burst(port):
    """120 clients that reset before the server accepts them: one client holds
    the server in recv while the others queue (listen's backlog is 128)."""
    hold = socket.create_connection(("127.0.0.1", port), timeout=5)
    hold.sendall(b"GET /")
    time.sleep(0.3)
    for _ in range(120):
        rst(socket.create_connection(("127.0.0.1", port), timeout=5))
    rst(hold)


def accept_failures(check, name, argv, src, port):
    """Run BIN argv on src with no free file descriptor past the listener,
    so accept fails: on macOS once per connection, on Linux without end.
    Checks that the server stops after 100 failures in a row."""
    p = subprocess.Popen(
        [BIN, *argv],
        stdin=subprocess.PIPE,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.PIPE,
        text=True,
        preexec_fn=lambda: resource.setrlimit(resource.RLIMIT_NOFILE, (4, 4)),
    )
    p.stdin.write(src)
    p.stdin.close()
    for _ in range(500):  # boot: refused until the server listens
        try:
            socket.create_connection(("127.0.0.1", port), timeout=1).close()
            break
        except OSError:
            time.sleep(0.01)
    for _ in range(300):
        if p.poll() is not None:
            break
        try:
            socket.create_connection(("127.0.0.1", port), timeout=1).close()
        except OSError:
            break
    try:
        p.wait(5)
    except subprocess.TimeoutExpired:
        kill(p)
    err = p.stderr.read()
    check(
        "accept-failures-bounded",
        p.returncode not in (0, -15, -9)
        and f"{name}: accept failed 100 times in a row; the last: Too many open files"
        in err,
        f"(code {p.returncode}) {err[-300:]!r}",
    )


def server_check(prefix, get_proc):
    """make_check wired to a boot()ed server: on failure, read its stderr if
    it already died, then kill it before dying."""

    def tail():
        p = get_proc()
        err = p.stderr.read() if p.poll() is not None else ""
        t = f"\n  server stderr:\n{err}" if err.strip() else ""
        kill(p)
        return t

    return make_check(prefix, tail)


def big_feed(n_items):
    """An RSS document with n_items entries."""
    items = "".join(
        f"    <item><title>Post {i}</title><link>http://e.com/{i}</link>"
        f"<description>Body {i}. {'pad ' * 10}</description></item>\n"
        for i in range(n_items)
    )
    return (
        '<?xml version="1.0"?>\n<rss version="2.0"><channel>'
        "<title>Big</title><link>http://e.com</link><description>d</description>\n"
        f"{items}</channel></rss>\n"
    )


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


# The linker makes the first thread's stack on a Mac as large as it can be. On Linux the run time makes a thread for that
STACK = ["-Wl,-stack_size,0x20000000"] if sys.platform == "darwin" else []


def linked(ssa, to, run_time=True):
    """Makes the program `to` of a text for qbe, with slap's run time or without. Gives what went wrong."""
    tls = subprocess.run(["pkg-config", "--libs", "openssl"], capture_output=True, text=True).stdout.split() or ["-lssl", "-lcrypto"]
    for cmd in (["qbe"], ["awk", "-f", "mend.awk"], ["cc", "-o", to, "-x", "assembler", "-", "-x", "none", *(["slap-run.o", "-pthread", "-lm", *tls, *STACK] if run_time else [])]):
        r = subprocess.run(cmd, input=ssa, capture_output=True, timeout=120)
        if r.returncode:
            return f"{cmd[0]}: {r.stderr[:600].decode(errors='replace')}"
        ssa = r.stdout
    return ""


def home(name):
    """The file of a library, a program or a test program, by its bare name."""
    return next(p for d in ("examples/lib", "examples", "tests") if os.path.exists(p := f"{d}/{name}.slap"))


def flat(text, where, seen):
    """A program with each file that it imports written out in place, so that a test can change a line of any of them and run it
    from any directory. No two of these files use one name. seen holds the files that are in it already."""

    def whole(m):
        path = os.path.normpath(os.path.join(where, m[1]))
        if path in seen:
            return ""
        seen.add(path)
        with open(path) as f:
            return flat(f.read(), os.path.dirname(path), seen)

    return re.sub(r'(?<!\\)"(\.\.?/[^"\n]*)" import', whole, text)


def source(name):
    """A program with its imports written out, by its bare name."""
    path = home(name)
    with open(path) as f:
        return flat(f.read(), os.path.dirname(path), {path})
