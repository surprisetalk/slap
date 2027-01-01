#!/usr/bin/env python3
"""Integration test for examples/serve.slap and examples/fetch.slap: boot the
server over a temp directory, drive it with raw sockets for the cases a polite
client cannot produce, then fetch from it with the repo's own client and compare
bytes."""

import os, random, socket, ssl, subprocess, sys, tempfile, threading, time

sys.path.insert(0, os.path.dirname(__file__))
import harness

SERVE_SRC, FETCH_SRC = harness.source("serve"), harness.source("fetch")

port = random.randint(20000, 40000)

with tempfile.TemporaryDirectory() as d:
    root = os.path.join(d, "www")
    os.makedirs(os.path.join(root, "sub"))
    with open(os.path.join(root, "index.html"), "w") as f:
        f.write("<h1>hello</h1>\n")
    with open(os.path.join(root, "a.txt"), "w") as f:
        f.write("plain text\n")
    with open(os.path.join(root, "sub", "n.txt"), "w") as f:
        f.write("nested\n")
    open(os.path.join(root, "a b"), "w").close()
    open(os.path.join(root, 'x<b>&"y'), "w").close()
    BIG = 256 << 20
    with open(os.path.join(root, "big.bin"), "wb") as f:
        f.truncate(BIG)
    # NULs and high bytes: the body must survive read -> send -> recv
    BINARY = bytes(range(256))
    with open(os.path.join(root, "b.bin"), "wb") as f:
        f.write(BINARY)
    # a file outside the root, to prove traversal cannot reach it
    with open(os.path.join(d, "secret.txt"), "w") as f:
        f.write("SECRET")

    def raw(payload, half_close=False):
        return harness.raw(port, payload, half_close=half_close, decode=False)

    def get(path, method=b"GET"):
        return raw(method + b" " + path + b" HTTP/1.0\r\n\r\n")

    def fetch(*argv, want_ok=True):
        r = subprocess.run(
            [harness.BIN, "127.0.0.1", str(port), *argv],
            input=FETCH_SRC.encode(),
            capture_output=True,
            timeout=20,
        )
        if want_ok and r.returncode != 0:
            harness.die(
                "serve", f"fetch {argv} crashed:\n{r.stderr.decode(errors='replace')}"
            )
        return r

    proc = harness.boot("serve", [str(port), root], SERVE_SRC, port)
    check, count = harness.server_check("serve", lambda: proc)

    try:
        # ---- ordinary GETs ----
        r = get(b"/a.txt")
        check("200-status", r.startswith(b"HTTP/1.0 200 OK\r\n"), repr(r[:40]))
        check("200-type", b"Content-Type: text/plain; charset=utf-8\r\n" in r)
        check("200-length", b"Content-Length: 11\r\n" in r)
        check("200-body", r.endswith(b"plain text\n"), repr(r[-20:]))
        check("html-type", b"text/html; charset=utf-8" in get(b"/index.html"))

        # the body is byte-transparent, which is the point of keeping it a byte
        # list from `read` all the way to `send`
        r = get(b"/b.bin")
        check("binary-length", b"Content-Length: 256\r\n" in r, repr(r[:120]))
        check("binary-body", r.split(b"\r\n\r\n", 1)[1] == BINARY, "all 256 bytes")
        check("binary-type", b"application/octet-stream" in r)

        # a large file: its bytes are counted, not kept
        c = socket.create_connection(("127.0.0.1", port), timeout=10)
        c.sendall(b"GET /big.bin HTTP/1.0\r\n\r\n")
        head, room, got = b"", bytearray(1 << 20), 0
        while b"\r\n\r\n" not in head and (part := c.recv(4096)):
            head += part
        head, _, body = head.partition(b"\r\n\r\n")
        while k := c.recv_into(room):
            got += k
        c.close()
        check("big-file", f"Content-Length: {BIG}".encode() in head and len(body) + got == BIG, f"{head!r} and {len(body) + got} bytes")

        # ---- directory listing ----
        r = get(b"/")
        check("index-200", r.startswith(b"HTTP/1.0 200 OK"), repr(r[:40]))
        for name in (b"a.txt", b"index.html", b"b.bin", b"sub"):
            check(
                f"index-lists-{name.decode()}",
                b'href="/' + name + b'"' in r,
                repr(r[-260:]),
            )
        # a name that serve refuses to fetch is listed without a link
        check("index-refused-name", b"<li>a b</li>" in r, repr(r[-260:]))
        check("index-escapes", b"<li>x&lt;b&gt;&amp;&quot;y</li>" in r, repr(r[-260:]))
        # absolute hrefs: a listing reached without a trailing slash still links
        # correctly, which a relative href would get wrong
        r = get(b"/sub")
        check("subdir-no-slash", b'href="/sub/n.txt"' in r, repr(r[-160:]))
        check("subdir-slash", b'href="/sub/n.txt"' in get(b"/sub/"))
        check("subdir-double-slash", b'href="/sub/n.txt"' in get(b"//sub"), "no link to another host")
        check("nested-file", get(b"/sub/n.txt").endswith(b"nested\n"))

        # ---- misses ----
        check(
            "404-missing", get(b"/nope.txt").startswith(b"HTTP/1.0 404"), "missing file"
        )
        check("404-missing-dir", get(b"/nope/").startswith(b"HTTP/1.0 404"))
        check("404-not-a-dir", get(b"/a.txt/x").startswith(b"HTTP/1.0 404"))
        check("404-name-too-long", get(b"/" + b"a" * 300).startswith(b"HTTP/1.0 404"))
        # a file or directory it cannot read is a 500 that names the reason
        if os.geteuid() != 0:
            locked = os.path.join(root, "locked.txt")
            with open(locked, "w") as f:
                f.write("x")
            os.chmod(locked, 0)
            r = get(b"/locked.txt")
            os.chmod(locked, 0o644)
            os.remove(locked)
            check(
                "500-unreadable-file",
                r.startswith(b"HTTP/1.0 500")
                and b"Cannot read /locked.txt: Permission denied." in r
                and root.encode() not in r,
                repr(r[-200:]),
            )
            lockdir = os.path.join(root, "lockdir")
            os.mkdir(lockdir)
            os.chmod(lockdir, 0)
            r = get(b"/lockdir/")
            os.chmod(lockdir, 0o755)
            os.rmdir(lockdir)
            check(
                "500-unreadable-dir",
                r.startswith(b"HTTP/1.0 500") and b"Permission denied." in r and root.encode() not in r,
                repr(r[-200:]),
            )

        # ---- traversal, raw and percent-encoded ----
        for label, path in [
            ("dotdot", b"/../secret.txt"),
            ("deep-dotdot", b"/sub/../../secret.txt"),
            ("encoded", b"/%2e%2e/secret.txt"),
            ("encoded-slash", b"/..%2fsecret.txt"),
            ("mixed", b"/%2E%2E/secret.txt"),
            ("backslash", b"/..\\secret.txt"),
        ]:
            r = get(path)
            check(
                f"traversal-{label}-refused",
                r.startswith(b"HTTP/1.0 403"),
                repr(r[:60]),
            )
            check(f"traversal-{label}-no-leak", b"SECRET" not in r)
        # a NUL in the target must not truncate the path check
        r = get(b"/a.txt\x00/../secret.txt")
        check("traversal-nul-refused", r.startswith(b"HTTP/1.0 400"), repr(r[:60]))
        check("traversal-nul-no-leak", b"SECRET" not in r)
        # A doubled slash is not a traversal: the target is always prefixed with
        # the root, so //etc/passwd resolves under it and is simply absent. It
        # must 404, not 403 -- refusing it would mean the rule is guessing.
        r = get(b"//etc/passwd")
        check("double-slash-404", r.startswith(b"HTTP/1.0 404"), repr(r[:60]))
        check("double-slash-no-leak", b"root:" not in r)
        # a path that merely contains dots is fine -- the rule is "..", not "."
        with open(os.path.join(root, "v1.2.3.txt"), "w") as f:
            f.write("dots ok\n")
        check("dots-allowed", get(b"/v1.2.3.txt").endswith(b"dots ok\n"))

        # ---- methods ----
        r = get(b"/a.txt", method=b"HEAD")
        check("head-200", r.startswith(b"HTTP/1.0 200 OK"), repr(r[:40]))
        check("head-declares-length", b"Content-Length: 11\r\n" in r, "must not be 0")
        check("head-no-body", r.split(b"\r\n\r\n", 1)[1] == b"", repr(r[-20:]))
        for m in (b"POST", b"PUT", b"DELETE", b"OPTIONS"):
            check(
                f"{m.decode()}-405",
                get(b"/a.txt", method=m).startswith(b"HTTP/1.0 405"),
            )

        # ---- malformed and hostile ----
        check("no-request-line", b"400" in raw(b"\r\n\r\n"), "empty request line")
        check("one-token", b"400" in raw(b"JUNK\r\n\r\n"))
        check("empty-path", b"403" in raw(b"GET ?x HTTP/1.0\r\n\r\n"))
        check("garbage", b"400" in raw(b"\x00\x01\x02\r\n\r\n"))
        r = raw(b"GET /a.txt HTTP/1.0\r\nX-Pad: " + b"x" * 9000 + b"\r\n\r\n")
        check("oversize-413", b"413" in r, repr(r[:80]))
        # a short request with no terminator is a disconnect, not an oversize
        # request, and must not be reported as one
        r = raw(b"GET /a.txt HTTP/1.0", half_close=True)
        check("early-close-not-413", b"413" not in r, repr(r[:80]))
        check("server-still-up", get(b"/a.txt").startswith(b"HTTP/1.0 200"))

        # ---- the client half ----
        r = fetch("/a.txt")
        check("fetch-body", r.stdout == b"plain text\n", repr(r.stdout))
        r = fetch("/a.txt", "-i")
        check(
            "fetch-i-status",
            r.stdout.startswith(b"HTTP/1.0 200\n"),
            repr(r.stdout[:40]),
        )
        check(
            "fetch-i-header", b"Content-Type: text/plain; charset=utf-8\n" in r.stdout
        )
        check("fetch-i-body", r.stdout.endswith(b"plain text\n"))
        r = fetch("/a.txt", "-I")
        check("fetch-I-status", r.stdout.startswith(b"HTTP/1.0 200\n"))
        check("fetch-I-no-body", b"plain text" not in r.stdout, repr(r.stdout))
        # parse-http reads the status off the response line, so a 404 must come
        # back as 404 and not as the 0 it would report for a request line
        r = fetch("/nope.txt", "-I")
        check(
            "fetch-404-status",
            r.stdout.startswith(b"HTTP/1.0 404\n"),
            repr(r.stdout[:40]),
        )
        check(
            "fetch-binary",
            fetch("/b.bin").stdout == BINARY,
            "the client must not mangle bytes either",
        )
        check("fetch-index", b'href="/a.txt"' in fetch("/").stdout)

        # client-side errors
        r = fetch("/a.txt", "-x", want_ok=False)
        check("fetch-bad-flag", r.returncode != 0 and b"unknown flag" in r.stderr)
        r = subprocess.run(
            [harness.BIN, "127.0.0.1", str(port)],
            input=FETCH_SRC.encode(),
            capture_output=True,
            timeout=20,
        )
        check("fetch-usage", r.returncode != 0 and b"usage" in r.stderr)
        # a port with nothing on it: report, do not hang
        r = subprocess.run(
            [harness.BIN, "127.0.0.1", "1", "/"],
            input=FETCH_SRC.encode(),
            capture_output=True,
            timeout=20,
        )
        check("fetch-refused", r.returncode != 0, "a dead port must fail, not hang")
        # a keep-alive server closes only when the request asks it to, so fetch must ask
        ka = socket.socket(); ka.bind(("127.0.0.1", 0)); ka.listen(1)
        def keep_alive():
            c, _ = ka.accept()
            req = c.recv(65536)
            c.sendall(b"HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok")
            if b"Connection: close" in req:
                c.close()
            else:
                tm = threading.Timer(10, c.close); tm.daemon = True; tm.start()
        threading.Thread(target=keep_alive, daemon=True).start()
        t0 = time.monotonic()
        r = subprocess.run(
            [harness.BIN, "127.0.0.1", str(ka.getsockname()[1]), "/"],
            input=FETCH_SRC.encode(), capture_output=True, timeout=20,
        )
        ka.close()
        took = time.monotonic() - t0
        check("fetch-closes", r.returncode == 0 and r.stdout == b"ok" and took < 5,
              f"fetch must send Connection: close; it took {took:.1f} s")
        # an IPv6 address stands in brackets in Host, since a colon ends the name there
        six = socket.socket(socket.AF_INET6); six.bind(("::1", 0)); six.listen(1); asked = []
        def ask_six():
            c, _ = six.accept()
            asked.append(c.recv(65536))
            c.sendall(b"HTTP/1.0 200 OK\r\n\r\nok")
            c.close()
        threading.Thread(target=ask_six, daemon=True).start()
        r = subprocess.run([harness.BIN, "::1", str(six.getsockname()[1]), "/"], input=FETCH_SRC.encode(), capture_output=True, timeout=20)
        check("fetch-ipv6-host", r.stdout == b"ok" and f"\r\nHost: [::1]:{six.getsockname()[1]}\r\n".encode() in asked[0], repr((r, asked)))
        six.close()
        # a body shorter than its Content-Length is an error whatever the status, not a short page
        for status in [b"200 OK", b"404 Not Found"]:
            cut = socket.socket(); cut.bind(("127.0.0.1", 0)); cut.listen(1)
            def cut_off():
                c, _ = cut.accept()
                c.recv(65536)
                c.sendall(b"HTTP/1.0 " + status + b"\r\nContent-Length: 100\r\n\r\ncut off")
                c.close()
            threading.Thread(target=cut_off, daemon=True).start()
            r = subprocess.run(
                [harness.BIN, "127.0.0.1", str(cut.getsockname()[1]), "/"],
                input=FETCH_SRC.encode(), capture_output=True, timeout=20,
            )
            cut.close()
            check("fetch-cut-body", r.returncode == 1 and r.stdout == b"" and b"does not name the body's 7 bytes" in r.stderr,
                  f"{status}: exit {r.returncode} {r.stdout!r} {r.stderr[-300:]!r}")
        # a server that sends a byte now and then holds the client for as long as a whole reply may take, made short here
        limit = "120000 =REPLY-MS"
        assert FETCH_SRC.count(limit) == 1 and harness.source("http").count(limit) == 1
        def dripped(wrap=lambda c: c):
            s = socket.socket(); s.bind(("127.0.0.1", 0)); s.listen(1)
            def drip():
                c = wrap(s.accept()[0])
                try:
                    c.recv(65536)
                    for b in b"HTTP/1.0 200 OK\r\n\r\n" + b"x" * 60:
                        c.sendall(bytes([b])); time.sleep(0.1)
                except OSError:
                    pass
                c.close()
            threading.Thread(target=drip, daemon=True).start()
            return s
        slow = dripped()
        r = subprocess.run([harness.BIN, "127.0.0.1", str(slow.getsockname()[1]), "/"], input=FETCH_SRC.replace(limit, "500 =REPLY-MS").encode(), capture_output=True, timeout=20)
        slow.close()
        check("fetch-drip", r.returncode == 1 and b"fetch: no whole reply within 0 s" in r.stderr, repr(r))
        # a path is one word of the request line, so it can't end it and add a header
        for path in ("/ HTTP/1.0\r\nEvil: 1", "/a b", "/\x7f"):
            r = fetch(path, want_ok=False)
            check("fetch-path", r.returncode == 1 and b"fetch: the path has a space or a control byte" in r.stderr, repr(r))
        # a reply that is not HTTP: the error names the host, the path and the reason
        bad = socket.socket(); bad.bind(("127.0.0.1", 0)); bad.listen(1)
        def junk():
            c, _ = bad.accept()
            c.recv(65536)
            c.sendall(b"junk\r\n\r\n")
            c.close()
        threading.Thread(target=junk, daemon=True).start()
        r = subprocess.run(
            [harness.BIN, "127.0.0.1", str(bad.getsockname()[1]), "/x"],
            input=FETCH_SRC.encode(), capture_output=True, timeout=20,
        )
        bad.close()
        check("fetch-junk", r.returncode == 1 and b"/x did not send an HTTP response: status line has no 3-digit code" in r.stderr,
              r.stderr.decode()[-600:])
        # connect-tls against a local server whose certificate a test CA signed. Without the CA the
        # certificate is refused; with SSL_CERT_FILE naming it, which OpenSSL honours, it is trusted.
        def openssl(*argv):
            subprocess.run(["openssl", *argv], capture_output=True, check=True, timeout=20, cwd=d)
        ec = ["-newkey", "ec", "-pkeyopt", "ec_paramgen_curve:prime256v1", "-nodes"]
        openssl("req", "-x509", *ec, "-keyout", "ca.key", "-out", "ca.pem", "-days", "1", "-subj", "/CN=slap-test-ca")
        openssl("req", "-new", *ec, "-keyout", "s.key", "-out", "s.csr", "-subj", "/CN=localhost")
        with open(os.path.join(d, "ext"), "w") as f:
            f.write("subjectAltName=DNS:localhost,IP:127.0.0.1\n")
        openssl("x509", "-req", "-in", "s.csr", "-CA", "ca.pem", "-CAkey", "ca.key", "-CAcreateserial",
            "-out", "s.pem", "-days", "1", "-extfile", "ext")
        tls_port = port + 1
        # -rev sends each line back reversed, so a reply proves both directions went through TLS
        srv = subprocess.Popen(["openssl", "s_server", "-accept", str(tls_port), "-cert", "s.pem", "-key", "s.key", "-rev", "-quiet"],
                               cwd=d, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        def tls(code, ca):
            env = dict(os.environ, SSL_CERT_FILE=os.path.join(d, "ca.pem")) if ca else None
            return subprocess.run([harness.BIN], input=code.encode(), capture_output=True, timeout=20, env=env)
        try:
            for _ in range(100):
                try:
                    socket.create_connection(("127.0.0.1", tls_port), timeout=1).close(); break
                except OSError:
                    time.sleep(0.05)
            probe = f"{{'ok (close \"connected\") 'no ()}} case print"
            r = tls(f"\"localhost\" {tls_port} connect-tls " + probe, ca=False)
            check("tls-untrusted", b"certificate verify failed: unable to get local issuer certificate" in r.stdout, repr(r.stdout + r.stderr))
            r = tls(f"\"localhost\" {tls_port} connect-tls (fail) else \"abc\\n\" send (fail) else drop 100 recv (fail) else print close", ca=True)
            check("tls-roundtrip", r.returncode == 0 and r.stdout == b"[99 98 97 10]\n", repr(r.stdout + r.stderr))
            r = tls(f"\"127.0.0.1\" {tls_port} connect-tls " + probe, ca=True)
            check("tls-ip", r.stdout == "connected\n".encode(), repr(r.stdout + r.stderr))
            # both reach the same server, whose certificate the CA vouches for, but under names that it does not hold:
            # getaddrinfo reads 127.1 as an address, and connect-tls takes it for a host name
            for host, why in (("127.1", b"hostname mismatch"), ("0.0.0.0", b"IP address mismatch")):
                r = tls(f"\"{host}\" {tls_port} connect-tls " + probe, ca=True)
                check(f"tls-other-name-{host}", b"certificate verify failed: " + why in r.stdout, repr(r.stdout + r.stderr))
            # a TLS session, a plain connection and a refused certificate take turns on the same few descriptors: a close
            # that keeps the old session would talk TLS to the plain server, and a failure that keeps its descriptor runs out
            code = '"\\r\\n" \'CRLF let ' + f"""0 (dup 40 lt) ('i let
              "localhost" {tls_port} connect-tls (fail) else "ab\\n" send (fail) else drop 9 recv (fail) else "ba\\n" expect close
              "127.0.0.1" {port} connect (fail) else "GET /a.txt HTTP/1.0" CRLF CRLF cat cat send (fail) else drop 8 recv (fail) else "HTTP/1.0" expect close
              "127.1" {tls_port} connect-tls {{'ok (close false) 'no (drop true)}} case assert
              i 1 add) while print"""
            r = subprocess.run(["sh", "-c", 'ulimit -n 16; exec "$0"', os.path.abspath(harness.BIN)], input=harness.given(code).encode(), capture_output=True, timeout=20, cwd=d,
                               env=dict(os.environ, SSL_CERT_FILE=os.path.join(d, "ca.pem")))
            check("tls-reused-descriptors", r.stdout == b"40\n", repr(r.stdout + r.stderr))
        finally:
            srv.kill(); srv.wait()
        # https-get against a local TLS server that answers by path. Python's SSLSocket.close sends no
        # close_notify; unwrap sends it first. 'whole says whether close_notify or Content-Length vouched.
        ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER); ctx.load_cert_chain(os.path.join(d, "s.pem"), os.path.join(d, "s.key"))
        names, goodbyes = [], []  # the name that each client asks for (SNI), and each close_notify that a client sent
        ctx.sni_callback = lambda sock, name, ctx: names.append(name)
        ls = socket.socket(); ls.bind(("127.0.0.1", 0)); ls.listen(8); hport = ls.getsockname()[1]
        def reply(path):
            if path == "/len": return b"200 OK", b"Content-Length: 2\r\n", False
            if path == "/nolen": return b"200 OK", b"", False
            if path == "/clean": return b"200 OK", b"", True
            if path == "/r1": return b"301 Moved", f"Location: https://localhost:{hport}/clean\r\n".encode(), True
            if path.startswith("/c"): return b"302 Found", f"Location: /c{int(path[2:]) + 1}\r\n".encode(), True
            if path == "/big": return b"200 OK", b"", True
            if path == "/h": return b"301 Moved", b"Location: http://localhost/x\r\n", True
            if path == "/rel": return b"301 Moved", b"Location: clean\r\n", True
            return b"404 Not Found", b"", True
        seen = []
        def tls_server():
            while True:
                try:
                    c, _ = ls.accept()
                except OSError:
                    return
                try:
                    t = ctx.wrap_socket(c, server_side=True)
                    req = t.recv(65536)
                    seen.append(req)
                    status, head, clean = reply(req.split(b" ")[1].decode())
                    t.sendall(b"HTTP/1.0 " + status + b"\r\n" + head + b"\r\nok" + b"z" * (b"/big" in req and 1 << 24))
                    if clean:
                        t.unwrap().close()
                        goodbyes.append(req)
                    else:
                        t.close()
                except OSError:
                    c.close()
        threading.Thread(target=tls_server, daemon=True).start()
        paths = ["/len", "/nolen", "/clean", "/r1", "/c0", "/h", "/rel", "/big"]
        hg = "".join(f"\"localhost\" {hport} \"{p}\" https-fetch {{'ok ('hr let hr 'body at hr 'whole at (\"1\") (\"0\") if cat) 'no ()}} case print\n" for p in paths)
        r = subprocess.run([harness.BIN], input=(harness.source("http") + hg).encode(),
                           capture_output=True, timeout=30, env=dict(os.environ, SSL_CERT_FILE=os.path.join(d, "ca.pem")))
        lines = r.stdout.decode(errors="replace").splitlines()
        check("https-unclean-with-length", lines[0:1] == ['ok1'], repr(lines))
        check("https-unclean-no-length", lines[1:2] == ['ok0'], repr(lines))
        check("https-clean", lines[2:3] == ['ok1'], repr(lines))
        check("https-redirect", lines[3:4] == ['ok1'], repr(lines))
        check("https-redirect-limit", lines[4:5] == ['https-get: more than 5 redirects; the last went to /c6'], repr(lines))
        check("https-redirect-downgrade", lines[5:6] == ['https-get: localhost redirects to http://localhost/x, which drops TLS'], repr(lines))
        check("https-redirect-relative", lines[6:7] == ['https-get: localhost redirects to clean, which is not an https URL or an absolute path'], repr(lines))
        check("https-too-large", lines[7:8] == ["https-get: the response is larger than 16 MiB"], repr(lines))
        check("https-sni", bool(names) and set(names) == {"localhost"}, repr(names))
        check("https-user-agent", bool(seen) and all(b"User-Agent: slap\r\n" in q for q in seen), repr(seen[:1]))
        check("https-host-port", bool(seen) and all(f"Host: localhost:{hport}\r\n".encode() in q for q in seen), repr(seen[:1]))
        slow = dripped(lambda c: ctx.wrap_socket(c, server_side=True))
        r = subprocess.run([harness.BIN], input=(harness.source("http").replace(limit, "500 =REPLY-MS") + f"\"localhost\" {slow.getsockname()[1]} \"/\" https-fetch {{'ok (drop \"whole\") 'no ()}} case print").encode(),
                           capture_output=True, timeout=20, env=dict(os.environ, SSL_CERT_FILE=os.path.join(d, "ca.pem")))
        slow.close()
        check("https-drip", r.stdout == b"https-get: no whole reply within 0 s\n", repr(r))
        # fetch asks over TLS with -s, and refuses a certificate that nobody it trusts has signed
        for ca, want in ((os.path.join(d, "ca.pem"), (0, b"ok", b"")), (os.devnull, (1, b"", b"certificate verify failed"))):
            r = subprocess.run([harness.BIN, "localhost", str(hport), "/clean", "-s"], input=FETCH_SRC.encode(), capture_output=True, timeout=20, env=dict(os.environ, SSL_CERT_FILE=ca))
            check("fetch-tls", (r.returncode, r.stdout) == want[:2] and want[2] in r.stderr, repr(r))
        for _ in range(100):
            if any(b"GET /clean" in q for q in goodbyes): break
            time.sleep(0.02)
        check("tls-close-notify", any(b"GET /clean" in q for q in goodbyes), f"{len(goodbyes)} clients ended their session")
        ls.close()
        # a client that resets is logged with its reason, and the server keeps serving
        harness.reset(port)
        check("reset-survives", get(b"/a.txt").startswith(b"HTTP/1.0 200"))
        harness.kill(proc)
        log = proc.stderr.read()
        check("reset-logged", "serve: recv failed: Connection reset by peer" in log, repr(log[-300:]))
        if os.geteuid() != 0:
            check("500-logged", f"serve: {root}/locked.txt: Permission denied" in log, repr(log[-300:]))
        harness.accept_failures(check, "serve", [str(port), root], SERVE_SRC, port)
    finally:
        harness.kill(proc)

print(f"serve: {count[0]} checks passed")
