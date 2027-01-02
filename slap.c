/* slap: a stack language on Goose's stacks (aardappel.github.io/goose). A pile only grows, so a ref into it stays good. A stack grows and
   shrinks, so nothing points into it. Slots lie inside the value. build finishes a pile or a stack into a list, which is read-only and
   shared by address. The text becomes nodes, and one walk goes over them twice. The first finds each word's general type, and knows only
   the shapes of values. The second writes each word out at its call with concrete types, and knows which pile each value and each ref
   belongs to. So sizes, stacks and releases are fixed before the program runs, and a value is 8-byte words with no tag. */
#include <locale.h>
#include <wchar.h>
#ifdef __APPLE__
#include <xlocale.h>
#endif
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdarg.h>
#include <signal.h>
#include <pthread.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <sys/random.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <dirent.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <spawn.h>
#include <poll.h>
#include <netinet/in.h>
#include <netdb.h>
#include <arpa/inet.h>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#else
#include <openssl/ssl.h>
#include <openssl/err.h>
#include <openssl/x509v3.h>
#endif
#ifdef SLAP_SDL
#include <SDL.h>
#include <SDL_syswm.h>
#ifdef __APPLE__
#include <objc/message.h>
#endif
#endif
typedef long long I; typedef unsigned long long U;
#define FOR(i, n) for (int i = 0; i < (n); i++)
static void *more(void *p, size_t n) { if (!(p = realloc(p, n))) { fprintf(stderr, "-- out of memory: no room for %zu bytes\n", n); exit(1); } return p; }
/* room for one more in v, which holds n of the c that it has room for */
#define GROW(v, n, c) do { if ((n) >= (c)) (v) = more((v), sizeof *(v) * ((c) = 2*(n) + 64)); } while (0)

/* ---- symbols and errors ---- */
static char **syms; static int nsyms, csyms;
static int sym(const char *s) { static int first[4096], *next, cnext; /* the symbols of one hash, the last made first, each as its number plus one */
    unsigned h = 0; for (const char *p = s; *p; p++) h = h*31 + (unsigned char)*p;
    h %= 4096; for (int i = first[h]; i; i = next[i-1]) if (!strcmp(syms[i-1], s)) return i-1;
    GROW(syms, nsyms, csyms); GROW(next, nsyms, cnext); next[nsyms] = first[h]; syms[nsyms] = strdup(s); first[h] = ++nsyms; return nsyms - 1; }
static int prelude_on = 1, later; /* later: in the second walk of this many loops */
static int delim(int c) { return !c || strchr(" \t\r\n()[]{}\"", c); }
/* A place in the user's text is its offset and 1, and 0 is a place in the prelude. Each file's text lies in text, from one offset to another.
   The first file is the program, and in the shell its lines lie around the others */
static char *text; static size_t ntext; static int user_at;
static const char *nul; /* a NUL byte that the program holds. Any other one ends a file */
typedef struct Node Node; typedef struct Bind Bind; typedef struct { Node *v; int n, c; } Nodes;
enum { N_INT, N_FLT, N_STR, N_SYM, N_WORD, N_BODY, N_LIST, N_REC, N_DEF, N_CASE, N_SIG, N_TYPE, N_SLOTS, N_IMPORT, N_PLATFORM };
/* y: an effect, [takes] and [gives]. b: the name that the first walk found here, and made: the one that let makes. outer: it stands outside of all brackets */
struct Node { int k, at, sym, prelude, outer; I i; char *w; Nodes x, y; Bind *b, *made; };
/* path is NULL for a program that is no file. own: the names that it defines. given: the platforms that it asks for */
typedef struct { int from, to, open, walked[2], nown; char *path; Nodes nodes; Bind **own; unsigned given; } File; static File *files; static int nfiles;
static int file_at(int at) { for (int f = 1; f < nfiles; f++) if (files[f].from < at && at <= files[f].to + 1) return f; return 0; }
static const char *shown_path(int f) { static char here[PATH_MAX]; size_t n = getcwd(here, sizeof here) ? strlen(here) : 0; const char *p = files[f].path; return n > 1 && !strncmp(p, here, n) && p[n] == '/' ? p + n + 1 : p; }
static const char *place(int at) { static char two[2][PATH_MAX + 32]; static int turn; char *b = two[turn ^= 1]; int f = file_at(at), n = 1; for (int i = f ? files[f].from : 0; i < at - 1; i++) n += text[i] == '\n' && (f || !file_at(i + 1));
    snprintf(b, sizeof *two, f ? "%s, line %d" : "%sline %d", f ? shown_path(f) : "", n); return b; }
static void head(int at) { fflush(stdout); fputs("-- ", stderr); if (at) fprintf(stderr, "%s: ", place(at)); }
/* the line that a place lies on, 100 bytes of it on each side, and a mark under its word */
static void point(int at) { if (!at) return; const char *s = text + at - 1, *a = s, *w = s + 1, *z = s, *e = text + ntext;
    while (a > text && a[-1] && a[-1] != '\n' && s - a < 100) a--; while (z < e && (*z || z == nul) && *z != '\n' && z - s < 100) z++; while (w < z && !delim(*s) && !delim(*w)) w++;
#define INSIDE(c) (((c) & 192) == 128) /* a byte inside a character */
    while (INSIDE(*a)) a++; while (z < e && INSIDE(*z)) z--;
    fputs("\n    ", stderr); fwrite(a, 1, (z - a), stderr); fputs("\n    ", stderr); for (; a < w; a++) if (!INSIDE(*a)) fputc(a >= s ? '^' : *a == '\t' ? '\t' : ' ', stderr); fputc('\n', stderr); }
static void fatal(int at, const char *f, va_list a) { head(at); vfprintf(stderr, f, a); if (later) fputs("\n   The first turn of the loop is fine. A later turn may meet this, when the piles and names of the first are gone", stderr); fputc('\n', stderr); point(at); exit(1); }
static __attribute__((format(printf, 1, 2))) void err(const char *f, ...) { va_list a; va_start(a, f); fatal(user_at, f, a); va_end(a); }

/* ---- reading ---- */
static Node *addn(Nodes *l, Node n) { GROW(l->v, l->n, l->c); l->v[l->n] = n; return &l->v[l->n++]; }
static const char *src; static int depth, text_float(const char *s, I n, char *to, double *d), import(const char *rel), is_prim(int s);
static int says(Nodes *l, int s) { FOR(i, l->n) if ((l->v[i].k == N_WORD && l->v[i].sym == s) || says(&l->v[i].x, s)) return 1; return 0; }
/* whether l ends with nodes of these kinds: an int, a float, a text, a symbol, a word, a body, a list, a record */
static int after(Nodes *l, const char *k) { int n = strlen(k), ok = l->n >= n; for (int i = 0; ok && i < n; i++) ok = k[i] == "iftswblr-------"[l->v[l->n - n + i].k]; return ok; }
/* The ifs inside ifs of (test) (body) ... (else), and n is the word if */
static void chain(Nodes *l, Nodes q, Node n) { Node els = q.v[q.n-1], ap = n; ap.sym = sym("apply");
    for (int i = q.n - 3; ; i -= 2) { Nodes o = {0}, *to = i ? &o : l; ap.at = q.v[i].at; addn(to, q.v[i]); addn(to, ap); addn(to, q.v[i+1]); addn(to, els); addn(to, n); if (!i) break; els.x = o; els.y = (Nodes){0}; els.at = q.v[i].at; } }
#define CLAUSES "case by a value takes pairs of a number or a text and a (body), then '_ and a (body) for the rest"
#define TAGS "case takes pairs of a 'tag and a (body)"
#define IFS "if takes pairs of a (test) and a (body), then an (else)"
static Nodes parse(int close) {
    Nodes l = {0}; int from = user_at; if (++depth > 1000) err("brackets nested more than 1000 deep");
    for (;;) {
        while (*src && strchr(" \t\r\n", *src)) src++;
        if (src[0] == '-' && src[1] == '-') { while (*src && *src != '\n') src++; continue; }
        if (!prelude_on) user_at = (int)(src - text) + 1;
        if (!*src) { if (close) { user_at = from; err("the text ends before the closing %c of this", close); } depth--; return l; }
        if (!strncmp(src, "\xef\xbb\xbf", 3)) err("a byte order mark: three bytes that some editors put at the start of a file. Save the file as UTF-8 without it");
        Node n = { .at = user_at, .prelude = prelude_on }; char c = *src; static const char BR[] = "([{)]}"; const char *br = strchr(BR, c);
        if (c == close) { src++; depth--; return l; }
        if (br) { int k = (int)(br - BR); if (k > 2) err("a stray %c", c); src++; n.k = N_BODY + k; n.x = parse(BR[k+3]); addn(&l, n); continue; }
        if (c == '"') { int cap = 0; n.k = N_STR;
            for (src++; *src != '"'; src++) { int b = (unsigned char)*src; if (!b) err("the text ends inside a string");
                if (b == '\\') { const char *e = *++src ? strchr("n\nt\tr\r\\\\\"\"", *src) : NULL; if (!e) err("a string has an unknown escape"); b = e[1]; }
                GROW(n.w, n.i, cap); n.w[n.i++] = (char)b; }
            if (!n.i) n.w = ""; src++; addn(&l, n); continue; }
        char b[128]; int m = 0; while (!delim(*src)) { if (m == 127) err("a word longer than 127 characters"); b[m++] = *src++; } b[m] = 0;
        if (b[b[0] == '-'] >= '0' && b[b[0] == '-'] <= '9') { char *e, to[128]; double d; errno = 0; n.i = strtoll(b, &e, 10);
            if (!*e && errno) err("%s does not fit in 64 bits", b); if (*e) { n.k = N_FLT; if (!text_float(b, m, to, &d)) err("'%s' is not a number, or lies outside of what a float holds", b); memcpy(&n.i, &d, 8); } addn(&l, n); continue; }
        if (b[0] == '\'') { n.k = N_SYM; n.sym = sym(b+1); addn(&l, n); continue; }
        /* .x is 'x at, =x is 'x let, and #x is 'x tag */
        if (strchr(".=#", b[0]) && b[1] && b[1] != b[0] && !(b[0] == '.' && b[1] >= '0' && b[1] <= '9')) { Node y = n; y.k = N_SYM; y.sym = sym(b+1); addn(&l, y); strcpy(b, b[0] == '.' ? "at" : b[0] == '=' ? "let" : "tag"); }
        n.k = N_WORD; n.sym = sym(b); Node *p = l.n ? &l.v[l.n-1] : NULL;
#define IS(w) !strcmp(b, w)
        int def = IS("def"); /* 'x v def is 'x v swap let, and with a body right there, it is (body) 'x let */
        if (def ? after(&l, "sb") : IS("let") && after(&l, "bs")) { Node body = p[-!def], name = p[-def]; n.k = N_DEF; n.sym = name.sym; n.at = name.at; n.outer = !close; n.x = body.x; n.y = body.y; l.n -= 2;
            /* a word that calls itself is known by its effect while its body is read */
            if (n.y.n && says(&n.x, n.sym)) { Node g = n; g.k = N_SIG; n.y = (Nodes){0}; addn(&l, g); } }
        else if (def) { n.w = "def"; n.sym = sym("swap"); addn(&l, n); n.sym = sym("let"); }
        else if (IS("case") && after(&l, "r") && p->x.n && strchr("ift", "iftswblr-------"[p->x.v[0].k])) {
            /* x {1 (A) 2 (B) '_ (C)} case is x =v {(v 1 eq) (A) (v 2 eq) (B) (C)} if, with a name that no program can write */
            Nodes q = p->x, to = {0}; int last = q.n - 2, kind = q.v[0].k; static int ncases; char v[32];
            if (q.n % 2 || q.v[last].k != N_SYM || strcmp(syms[q.v[last].sym], "_")) err(CLAUSES); if (kind == N_FLT) err("case takes tags, ints or texts. Compare floats with if");
            /* each clause is an if inside the one before it, and the C stack ends somewhat later */
            if (last / 2 > 200) err("case by a value takes 200 values at most, and this one has %d. Look the value up in a list instead", last / 2);
            snprintf(v, sizeof v, "case's value %d", ncases++); Node let = n, name = n, eq = n; let.sym = sym("let"); let.w = "case"; name.sym = sym(v); eq.sym = sym("eq"); *p = name; p->k = N_SYM; addn(&l, let);
            for (int i = 0; i <= last; i += 2) { Node *lit = &q.v[i], test = n; if (lit[1].k != N_BODY) err(CLAUSES); if (i == last) { addn(&to, lit[1]); break; }
                if (lit->k != kind) err("case by a value takes numbers alone or texts alone, and this one has both or something else");
                for (int j = 0; j < i; j += 2) if (q.v[j].i == lit->i && (kind == N_INT || !memcmp(q.v[j].w, lit->w, lit->i))) { user_at = lit->at; err("case has this value twice"); }
                test.k = N_BODY; test.at = name.at = eq.at = lit->at; addn(&test.x, name); addn(&test.x, *lit); addn(&test.x, eq); addn(&to, test); addn(&to, lit[1]); }
            n.sym = sym("if"); chain(&l, to, n); continue; }
        else if (IS("case")) { if (!after(&l, "r")) err("case needs its {'name (body) ...} right before it"); n.k = N_CASE; n.x = p->x; l.n--; if (!n.x.n || n.x.n % 2) err(TAGS); FOR(i, n.x.n) if (n.x.v[i].k != (i % 2 ? N_BODY : N_SYM)) err(TAGS); }
        else if (IS("import")) { if (!after(&l, "t")) err("import needs a written path right before it, as in: \"./nodes.slap\" import"); if (close) err("import stands outside of all brackets"); if (memchr(p->w, 0, p->i) || p->i >= PATH_MAX) err("this can't be a path");
            char path[PATH_MAX]; snprintf(path, sizeof path, "%.*s", (int)p->i, p->w); l.n--; n.k = N_IMPORT; n.i = import(path); }
        else if (IS("platform")) { if (!after(&l, "s")) err("platform needs a written name right before it, as in: 'terminal platform"); if (close) err("platform stands outside of all brackets"); n.sym = p->sym; l.n--; n.k = N_PLATFORM; }
        else if (IS("slots")) { if (!after(&l, "i") || p->i < 0 || p->i > 4096) err("slots needs a written number right before it, 0 to 4096, as in: 4 slots. How many is part of the type"); n.k = N_SLOTS; n.i = p->i; l.n--; }
        else if (IS("effect") && after(&l, "llb")) { n = *p; n.y = (Nodes){0}; addn(&n.y, p[-2]); addn(&n.y, p[-1]); l.n -= 3; }
        else if (IS("effect")) { if (!after(&l, "sll")) err("effect needs [takes] [gives] (body) before it, as in: 'area [int int] [int] (mul) effect def. For two words that call each other it takes 'name [takes] [gives], and the body follows later"); n.k = N_SIG; n.sym = p[-2].sym; addn(&n.y, p[-1]); addn(&n.y, *p); l.n -= 3; }
        else if (IS("type")) { if (!after(&l, "sl")) err("type needs 'name [what it stands for] before it"); n.k = N_TYPE; n.sym = p[-1].sym; n.x = p->x; l.n -= 2; }
        else if (IS("if") && after(&l, "r") && p->x.n && p->x.v[0].k == N_BODY) { /* {(test) (body) ... (else)} if is ifs inside ifs */
            Nodes q = p->x; l.n--; if (q.n < 3 || q.n % 2 == 0) err(IFS); FOR(i, q.n) if (q.v[i].k != N_BODY) err(IFS); chain(&l, q, n); continue; }
        else if (IS("ask") || IS("of")) { /* (f) 'x ask is (f swap) 'x edit swap, and 'x of is (dup) 'x edit swap. Where no name is written, of finds it on the stack: (dup) swap edit swap */
            int ask = IS("ask"); if (ask && (!(after(&l, "bs") || after(&l, "bw")) || (p->k == N_WORD && is_prim(p->sym)))) err("ask needs its (body) and a 'name right before it, as in: r (count) 'xs ask"); if (!p) err("of needs a 'name before it");
            Node f = { .k = N_BODY, .at = n.at, .prelude = n.prelude }, w = n, name = *p; int held = !ask && name.k != N_SYM; l.n -= !held; if (ask) { l.n--; addn(&f.x, p[-1]); w.sym = sym("apply"); addn(&f.x, w); w.sym = sym("swap"); } else w.sym = sym("dup"); addn(&f.x, w);
            addn(&l, f); if (held) { name = n; name.w = "of"; name.sym = sym("swap"); } addn(&l, name); n.w = ask ? "ask" : "of"; n.sym = sym("edit"); addn(&l, n); n.w = NULL; n.sym = sym("swap"); }
        addn(&l, n); } }

static void add_text(const char *s, size_t n) { text = more(text, ntext + n + 1); memcpy(text + ntext, s, n); text[ntext += n] = 0; }
/* NOTE: 16 MiB at most. Alternative: read to the end. A program that never ends would fill the disk with swap. */
static void slurp(FILE *f, const char *what) { char b[65536]; size_t n, from = ntext; while ((n = fread(b, 1, sizeof b, f)) > 0) { add_text(b, n); if (ntext > 16 << 20) err("the program is longer than 16 MiB. Data comes from read, not from the program's text"); }
    if (ntext > from + 1 && text[from] == '#' && text[from+1] == '!') text[from] = text[from+1] = '-'; /* the line that lets a file run by its name is a comment */
    if (ferror(f)) err("can't read %s: %s", what, strerror(errno)); }
static void no_nul(size_t from) { nul = memchr(text + from, 0, ntext - from); if (nul) { user_at = (int)(nul - text) + 1; err("the program holds a NUL byte"); } }
/* NOTE: A file is known by where it really is, so it is read once, whichever paths lead there. Alternative: by the path as written. Two links to one file would then define each of its words twice. */
static int load(const char *full, const char *rel, const char *dir) { static int open; char real[PATH_MAX]; int at = user_at, d = depth; FILE *f = realpath(full, real) ? fopen(real, "rb") : NULL; if (!f) err("can't import \"%s\" from %s: %s", rel, *dir ? dir : "/", strerror(errno));
    FOR(i, nfiles) if (files[i].path && !strcmp(files[i].path, real)) { if (files[i].open) err("\"%s\" is a file that leads here by its own imports, so neither can be first. Move what both need to a third file", rel); fclose(f); return i; }
    if (open == 100) err("imports that lead to imports, more than 100 deep");
    size_t back = (src - text); add_text("", 1); files = more(files, (nfiles + 1) * sizeof *files); int me = nfiles++; files[me] = (File){ .from = ntext, .to = INT_MAX - 1, .open = 1, .path = strdup(real) };
    slurp(f, rel); fclose(f); files[me].to = ntext; no_nul(files[me].from); add_text("", 1); src = text + files[me].from; depth = 0; open++; Nodes l = parse(0); open--; files[me].nodes = l; files[me].open = 0; depth = d; src = text + back; user_at = at; return me; }
/* A path starts from the directory of the file that says it. What is no file, such as a pipe or a terminal, says it from the working directory. */
static int import(const char *rel) { char dir[PATH_MAX] = ".", full[2*PATH_MAX]; if (strncmp(rel, "./", 2) && strncmp(rel, "../", 3)) err("import takes a path that starts with ./ or ../, from the directory of this file, and this is \"%s\"", rel);
    int by = file_at(user_at); if (files[by].path) { snprintf(dir, sizeof dir, "%s", files[by].path); *strrchr(dir, '/') = 0; } snprintf(full, sizeof full, "%s/%s", dir, rel); return load(full, rel, dir); }
/* The file of examples/lib that defines a word outside of all brackets, or NULL. NOTE: It reads the files when a word is unknown.
   Alternative: an index that make writes. It costs a build step, and a file that goes stale. */
static const char *library_of(int s) { static char path[300]; DIR *d = opendir("examples/lib"); files[0].open = 0;
    for (struct dirent *e; d && (e = readdir(d));) { size_t n = strlen(e->d_name); if (*e->d_name == '.' || n < 6 || strcmp(e->d_name + n - 5, ".slap")) continue; snprintf(path, sizeof path, "examples/lib/%s", e->d_name); int k = load(path, path, "."); Nodes l = files[k].nodes;
        FOR(i, l.n) { Node *q = &l.v[i]; if ((q->k == N_DEF || q->k == N_SYM) && q->sym == s) return path; } }
    return NULL; }

/* ---- types ----
   A type is a place in ty, with at most two types inside it, a and b, and 0 for none. So one walk over a and b goes through each of them.
   T_SEQ is a container of a, and b is its T_KIND: the kinds that it may still be, in flags, and how many slots in sym, or -1. T_REC and T_TAG are a record
   and an either over a row of fields, T_FN is a body from the stack a to the stack b, and a T_OWN is a type that names itself. lvl is its first
   term then, which every use shares, and ex what it stands for. r: in the second pass, the region of an open pile, a ref or a type with refs in it. */
enum { T_VAR, T_INT, T_BOOL, T_FLT, T_SYM, T_BYTE, T_SOCK, T_SEQ, T_REF, T_REC, T_TAG, T_OWN, T_FN, T_KIND, R_EXT, R_NIL, S_EXT, S_NIL };
enum { LIST = 1, PILE = 2, STACK = 4, SLOTS = 8, PACK = 16, PACKED = 32, OWNED = PILE|STACK|PACK, ANY = 63 };
enum { NOOWN = 1, NOFN = 2, NUM = 4, LANED = 8, TWICE = 16 }; /* what a type may not become: what has one owner, a body, anything but an int or a float, anything but those and slots of them. TWICE: an effect takes two values of this type, which its caller picks */
#define GEN 1000000
/* shut: nothing in the type can still change, so no walk needs to go in, nor restrict_ for the flags in passed. met: an older variable took it in */
typedef struct { uint8_t k, shut, flags, passed, met; int lvl, a, b, sym, r, to, ex, sz; } Ty;
static Ty *ty; static int nty, cty; static int lvl, elab; /* elab: in the second pass */
/* NOTE: Compiling takes at most a million words in a pass, once each word is written out at its calls, eight million types,
   which are 336 MB, and a hundred million steps from type to type, about a second. Alternative: no limit. Thirty words that each call the one before twice then
   take all of the memory, and thirty records that each hold the one before twice take minutes. */
#define WORDS_MAX 1000000
#define TYPES_MAX (1 << 23)
#define FNS_MAX 100000
#define STEPS_MAX 100000000
static void too_long(int max, const char *what) { err("the program is too long to compile: it takes more than %d %s, once each word is written out at its calls. If a word calls another twice, and that one too, the length doubles each time: give one of them an effect, as in 'name [takes] [gives] (body) effect def, so that it is compiled once. If a record holds another twice, and that one too, its size doubles: keep them in a pile. If the program holds a long list, read it from a file", max, what); }
static void step(void) { static int steps; if (++steps > STEPS_MAX) too_long(STEPS_MAX, "steps over its types"); }
static int mk(int k, int a, int b) { if (nty == TYPES_MAX) too_long(TYPES_MAX, "types"); GROW(ty, nty, cty); ty[nty] = (Ty){ .k = (uint8_t)k, .a = a, .b = b, .to = -1, .lvl = lvl, .sz = -1 }; return nty++; }
static int var_f(int f) { int v = mk(T_VAR, 0, 0); ty[v].flags = (uint8_t)f; return v; }
static int var(void) { return var_f(0); }
/* Shortens the chain of links on its way, since each row of a list can add one. */
static int find(int t) { for (int u; (u = ty[t].to) >= 0; t = u) if (ty[u].to >= 0) ty[t].to = u = ty[u].to; return t; }
static int tint, tbool, tflt, tsym, tbyte, tsock, tlisten, snil, rnil, tunit;
static int kind(int m) { int k = mk(T_KIND, 0, 0); ty[k].flags = (uint8_t)m; ty[k].sym = -1; return k; }
static int slots(int n) { int k = kind(SLOTS); ty[k].sym = n; return k; }
static int seq(int e, int k) { return mk(T_SEQ, e, k); }
static int list(int e) { return seq(e, kind(LIST)); }
static int rext(int s, int t, int r) { int x = mk(R_EXT, t, r); ty[x].sym = s; return x; }
static int open_(Ty x) { return x.k == T_VAR || (x.k == T_KIND && (x.flags & (x.flags - 1) || (x.flags == SLOTS && x.sym < 0))); } /* whether it can still become something */
static int is(int t, int k) { return ty[find(t)].k == k; }
static int kinds(int t) { Ty x = ty[find(t)]; return x.k == T_SEQ ? ty[find(x.b)].flags : 0; } /* the kinds of container that t may be */
static int lone(int t) { int r = find(ty[find(t)].a); return ty[r].k == R_EXT && !is(ty[r].b, R_EXT); } /* an either with one tag, which takes no word */

static int shown[64], nshown, hide_rest; static void show(char *o, int t);
static void put(char *o, const char *s) { size_t n = strlen(o); if (n + strlen(s) + 1 < 4096) strcpy(o + n, s); }
static void showvar(char *o, int t) { int i = 0; while (i < nshown && shown[i] != t) i++; if (i == nshown && nshown < 64) shown[nshown++] = t; char b[8]; snprintf(b, 8, i < 26 ? "'%c" : "'%c2", 'a' + i % 26); put(o, b); }
/* The fields are in the order in which a record prints: by name */
static void showrow(char *o, int r) { int e[256], n = 0; for (r = find(r); ty[r].k == R_EXT && n < 256; r = find(ty[r].b)) { int i = n++; for (; i && strcmp(syms[ty[e[i-1]].sym], syms[ty[r].sym]) > 0; i--) e[i] = e[i-1]; e[i] = r; }
    put(o, "{"); FOR(i, n) { put(o, i ? " '" : "'"); put(o, syms[ty[e[i]].sym]); put(o, " "); show(o, ty[e[i]].a); } if (ty[r].k != R_NIL) { if (n) put(o, " "); show(o, r); } put(o, "}"); }
static int rest_of(int s) { for (s = find(s); ty[s].k == S_EXT; ) s = find(ty[s].a); return s; }
static void showstack(char *o, int s) { int hr = hide_rest; hide_rest = 0; int c[256], n = 0; for (s = find(s); ty[s].k == S_EXT && n < 256; s = find(ty[s].a)) c[n++] = ty[s].b; put(o, "["); if (ty[s].k == T_VAR && !hr) { showvar(o, s); if (n) put(o, " "); }
    while (n--) { show(o, c[n]); if (n) put(o, " "); } put(o, "]"); hide_rest = hr; }
/* NOTE: The name of a kind, as list-or-slots, never says that a pack may stand there too, and an effect that says such a name takes none. Alternative: name it. Each effect over each then has another name. */
static void showkind(char *o, Ty x) { int m = x.flags, one = !(m & (m - 1)); char z[32]; const char *sep = " "; if (m == SLOTS && x.sym >= 0) { snprintf(z, 32, " %d slots", x.sym); put(o, z); return; } if ((m & 15) == 15) { put(o, " container"); return; } if (!one && m & 15) m &= 15;
    FOR(i, 6) if (m >> i & 1) { put(o, sep); put(o, (const char *[]){ "list", "pile", "stack", "slots", "pack", "packed" }[i]); sep = "-or-"; } }
static int is_text(int t) { return kinds(t) == LIST && is(ty[find(t)].a, T_BYTE); }
static void show(char *o, int t) { if (strlen(o) > 4000) { put(o, "..."); return; } t = find(t); Ty x = ty[t]; static const char *atoms[] = { [T_INT] = "int", [T_BOOL] = "bool", [T_FLT] = "float", [T_SYM] = "sym", [T_BYTE] = "byte" };
    switch (x.k) { case T_INT: case T_BOOL: case T_FLT: case T_SYM: case T_BYTE: put(o, atoms[x.k]); break; case T_SOCK: put(o, x.sym ? "listener" : "socket"); break; case T_OWN: put(o, syms[x.sym]); break;
    case T_SEQ: if (is_text(t)) put(o, "str"); else { show(o, x.a); showkind(o, ty[find(x.b)]); } break;
    case T_REC: case T_TAG: showrow(o, x.a); if (x.k == T_TAG) put(o, " either"); break; case T_REF: show(o, x.a); put(o, " ref"); break;
    case T_FN: if (elab) put(o, "a body"); else { int hr = hide_rest, same = rest_of(x.a) == rest_of(x.b); put(o, "("); hide_rest = same; showstack(o, x.a); put(o, " "); hide_rest = same; showstack(o, x.b); put(o, ")"); hide_rest = hr; } break;
    default: if (x.flags & (NUM|LANED)) put(o, "number"); else if (x.sym) { put(o, "'"); put(o, syms[x.sym]); } else showvar(o, t); } } /* a variable with a sym is one that an effect names */
static const char *str_of(int t) { static char buf[8][4096]; static int turn; char *o = buf[turn++ & 7]; *o = 0; if (is(t, S_EXT) || is(t, S_NIL)) showstack(o, t); else show(o, t); return o; }

/* ---- regions ----
   A region is what a ref may point into: an open pile, what was finished, or what only the caller of a word with an effect knows. The second pass
   gives one to each pile that it makes, and unifying two refs makes one of theirs. So who may store, view and keep a pile is asked here alone.
   NOTE: The first pass knows no region, so which pile is which is checked at each call, and a word that nothing calls is planned once for it. Alternative: regions in
   general types. Each then needs a rule for how it is copied, made general and finished. */
enum { VIEWED = 1, CHANGED = 2, MIXED = 4, STORED = 8, OPEN = 16, SHUT = 32, PACKY = 64, FOREIGN = 128, HELD = 256 }; /* HELD: an effect takes this pile, and the call will say which it is */
static struct { int to, bits, home, shut; } *rg; static int nrg = 1, crg, clock_, instn, settled, comparing; /* shut: when a pile was finished, by clock_. instn: the word with an effect that is planned, or 0. settled: types older than it are, since its callers were planned with them. comparing: eq takes refs into any two piles */
static int region(int bits) { GROW(rg, nrg, crg); rg[nrg].to = 0; rg[nrg].bits = bits; rg[nrg].home = instn; rg[nrg].shut = 0; return nrg++; }
static int rfind(int r) { while (rg[r].to) r = rg[r].to; return r; }
static const char *viol; static int no(const char *why) { viol = why; return 0; }
#define FINISHED "a finished list never changes. Copy it into a new one: pile (xs (push) each ...) build"
/* NOTE: A pile that is viewed is never put or stored to, anywhere, so a list never changes. Alternative: refuse a change only while a view is still used. It takes a liveness check through every loop and word. */
static int carried; static int mark_bits(int r, int bits) { r = rfind(r); int b = rg[r].bits, n = b | bits; if (n == b) return 1; rg[r].bits = n; carried = 1;
    if (n & VIEWED && n & CHANGED) return no("this pile is both viewed as a list and changed with put or store, and a list never changes. Use two piles, or read it with count and peek");
    if (n & MIXED && n & STORED) return no("a ref into this pile stands in one place with a ref into a finished list: in an if, a case, a container, a call or a later turn of a loop. From there on the checker can't tell them apart, and a list never changes. Keep the two apart, or keep an index"); return 1; }
static void mark_pile(int r, int bits, const char *w) { if (r && !mark_bits(r, bits)) err("%s: %s", w, viol); }
#define ONLY_LOADS "an element of a pack never changes, since another could take more room, so a ref to it only loads"
static int seen(int r) { return rg[r].home == instn ? rg[r].bits : (rg[r].bits & PACKY) | SHUT; } /* a word with an effect can't tell whether a pile outside it is still open */
/* NOTE: A ref into a list may also meet a ref into an open pile. The pile is then MIXED, and nothing stores through a ref into it. Alternative: refuse it. A loop could then not collect a ref while its pile is open. */
static int meet(int a, int b, int owner) { if (!elab) return 1; a = rfind(a); b = rfind(b); if (a == b || !a || !b || (comparing && !owner)) return 1; enum { KNOWN = OPEN|SHUT|FOREIGN|HELD }; if (!(seen(a) & KNOWN)) { int t = a; a = b; b = t; } int x = seen(a), y = seen(b);
    if (!(y & KNOWN)) { /* nothing is known of b yet but what is done through it */ if (y & STORED && x & (SHUT|PACKY)) return no(x & PACKY ? ONLY_LOADS : "a finished list never changes, so a ref into it only loads. This ref is stored through, or an effect says that it points into a pile that is still open"); rg[b].to = a; return mark_bits(a, rg[b].bits); }
    if ((x ^ y) & PACKY && !owner) return no("one ref points into a pack and the other does not, and load reads the two in different ways");
    if ((x | y) & HELD && (owner || !((x | y) & SHUT))) { int h = x & HELD ? a : b; rg[h].to = a + b - h; return mark_bits(a, rg[h].bits & ~HELD); }
    if (owner) return no("this puts another pile in the place of one it was given. A body must hand back the same pile, and a word its piles in the order it took them. And keep refs into two piles apart");
    if (x & PACKY || x & y & SHUT) return 1;
    if ((x | y) & FOREIGN && (x | y) & STORED && (x | y) & SHUT) return no("the ref in the effect points into a pile that only the word's caller knows, and this one into a list. Without an effect the word can do this, unless it calls itself"); if (x & SHUT) return mark_bits(b, MIXED); if (y & SHUT) return mark_bits(a, MIXED);
    return no("these refs point into two different piles: keep refs into two piles apart. Two refs of one type in an effect point into one pile"); }

static int least(Ty x) { return x.k != T_KIND ? x.flags & (NUM|LANED) ? tint : tunit : x.flags == SLOTS ? slots(0) : kind(LIST); } /* what an open type stands for when nothing says it */
static int *copied, ccopied, turns, turn_; static int rmap[128], frozen[64], nfrozen; enum { INST, LEARNED, FREEZE }; static int copying;
#define SELF (-128) /* the region of the refs in a type that names itself, as it is written */
static int opened(int t);
static int fields_of(int t) { t = find(t); return ty[t].k == T_OWN ? opened(t) : t; } /* what a type that names itself stands for */
static int same(int a, int b) { step(); a = find(a); b = find(b); if (a == b) return 1; Ty x = ty[a], y = ty[b]; return x.k == y.k && x.k != T_VAR && x.sym == y.sym && x.flags == y.flags && x.r == y.r && !x.a == !y.a && !x.b == !y.b && (x.k != T_OWN || x.lvl == y.lvl) && (!x.a || same(x.a, y.a)) && (!x.b || same(x.b, y.b)); }
typedef struct { int s, t, o; } Field; static int fields(int row, Field *f);
/* What a type's region becomes in a copy. In an effect it is a number below 0, one for each pile and for each type of ref that no pile there holds */
static int region_in(int r) { if (copying == FREEZE) { r = rfind(r); int i = 0; while (i < nfrozen && frozen[i] != r) i++; if (i == 64) err("more than 64 piles in one effect"); if (i == nfrozen) frozen[nfrozen++] = r; return -i-1; }
    if (copying == LEARNED || !r) return region(0); if (r > 0) return r; int *m = &rmap[-r-1]; if (!*m) *m = region(0); return *m; }
/* A copy of a type. INST is a word's own of its general type. LEARNED is what the first pass found, without its bodies. FREEZE is what a word with an effect is planned for: what is still open then stands for nothing */
static int copy(int t) { step(); t = find(t); Ty x = ty[t]; if (!t || x.shut) return t; if (open_(x)) { if (copying == FREEZE) return least(x); if (x.lvl != GEN) return t; }
    if (2*t+1 < ccopied && copied[2*t] == turn_) return copied[2*t+1]; int n, turn = turn_;
    if (x.k == T_VAR) n = var_f(x.flags); else if (open_(x)) { n = kind(x.flags); if (copying == LEARNED && x.flags & OWNED) { int r = region(0); ty[n].r = r; } } /* of a pile that it may be, nothing is known */ else if (x.k == T_FN && copying) { if (copying == FREEZE) err("a word with an effect can't take or give a body"); n = var(); }
    else if (copying == FREEZE && (x.k == T_REC || x.k == T_TAG)) { Field f[256]; int m = fields(x.a, f), r = rnil; while (m--) r = rext(f[m].s, copy(f[m].t), r); n = mk(x.k, r, 0); }
    else { int a = copy(x.a), b = copy(x.b), r = elab && (x.k == T_REF || (x.k == T_OWN && ty[x.lvl].passed) || (x.k == T_KIND && x.flags & OWNED)) ? region_in(x.r) : x.k == T_OWN && elab ? 0 : x.r;
        if (elab && x.k == T_KIND && x.r < 0 && r > 0 && !(rg[rfind(r)].bits & (OPEN|SHUT|FOREIGN))) rg[r].bits |= HELD | (x.flags == PACK ? PACKY : 0);
        /* a record always gets a copy, since unify may link it to a type that names itself */
        if (x.k != T_REC && x.k != T_TAG && a == find(x.a) && b == find(x.b) && r == x.r) n = t; else { n = mk(x.k, a, b); ty[n].sym = x.sym; ty[n].flags = x.flags; ty[n].r = r; if (x.k == T_OWN) ty[n].lvl = x.lvl; else ty[n].ex = x.ex; } }
    if (2*t+1 >= ccopied) { int from = ccopied; ccopied = 2*cty; copied = more(copied, ccopied * sizeof *copied); memset(copied + from, 0, (ccopied - from) * sizeof *copied); }
    copied[2*t] = turn; copied[2*t+1] = n; return n; }
static int copy_as(int how, int t) { int was = copying; copying = how; turn_ = ++turns; t = copy(t); copying = was; return t; }
static int inst(int t) { memset(rmap, 0, sizeof rmap); return copy_as(INST, t); }
static int opened(int t) { Ty x = ty[t]; if (!elab || !ty[x.lvl].passed) return ty[x.lvl].ex; if (x.ex) return x.ex; int self = rmap[127], turn = turn_; rmap[127] = x.r; int n = copy_as(INST, ty[x.lvl].ex); rmap[127] = self; turn_ = turn; return ty[t].ex = n; }

/* ---- unifying ---- */
#define OWNER "a pile, a stack or a pack has one owner, so it can't be named, copied, dropped or put in a container. Leave it on the stack, or finish it with build"
#define NUMBER "it is neither an int nor a float"
/* Why a container of the kinds g can't be one of the kinds w */
static int kind_no(int g, int w) { enum { PACKS = PACK|PACKED }; if (w && !(w & (w - 1)) && g & (g - 1)) { int t = g; g = w; w = t; }
    return no(g & (g - 1) ? !(g & OWNED) || !(w & OWNED) ? OWNER : "no kind of container takes all that is done to this one" : comparing && g & (PILE|STACK) && w & (PILE|STACK) ? "one is a pile and the other a stack" : w == PACK && !(g & PACKS) ? "it must be a pack"
        : g & PACKS || !(w & ~PACKS) ? g == PACKED && w & PACK ? "a finished pack never changes. Copy it into a new one: pack (xs append ...) build" : g == PACK && (w & PACKED || w == SLOTS) ? "it is still open, and could change while each goes over it. Finish it with build first" : "the elements of a pack differ in size, so none is found by its place. each goes over them once build is done, list makes a list of them, and push-ref leaves a ref to the one it pushes"
        : g == SLOTS ? w == LIST ? "slots are not a list. list makes one of them: [1 2] list" : "slots lie inside the value, which moves, so nothing can point into them. Use a pile, or a finished list: [1 2] list"
        : w == SLOTS && g == LIST ? "of the containers, only slots will do here. 8 slots xs append makes slots of a list of 8 elements, and each goes over any list" : g == LIST ? FINISHED
        : g == STACK ? "a stack can shrink, so nothing may point into it. Use a pile" : w & STACK ? "a pile only grows, so that what points into it stays good. Use a stack" : w & PACKED || w == SLOTS ? "it is still open, and could change while each goes over it. Loop over its view, or over count and peek" : "it is still open. Finish it with build first, or take its view"); }
static int is_settled(int t) { return t >= settled || no("the type of a name outside this word isn't known when the word is planned"); }
static int allow(int k, int m) { k = find(k); Ty x = ty[k]; m &= x.flags; if (m == x.flags) return 1; if (!m || !is_settled(k)) return 0; ty[k].flags = (uint8_t)m; return 1; }
/* Refuses what the flags say anywhere in t, now and in whatever t's variables become. */
static int restrict_(int t, int f) { step(); t = find(t); Ty x = ty[t]; if (!t || (x.shut && (x.passed & f) == f)) return 1; int n = f & (NUM|LANED), ok = 1; const char *neither = f & NUM ? NUMBER : NUMBER ", nor slots of them";
    if (x.k == T_VAR) { ty[t].flags |= (uint8_t)f; return 1; }
    if (x.k == T_SEQ && n == LANED) { Ty e = ty[find(x.a)]; ok = e.k == T_VAR || e.k == T_INT || e.k == T_FLT ? (allow(x.b, SLOTS) || kind_no(LIST, SLOTS)) && restrict_(x.a, NUM) : no(neither); }
    else if (n) ok = x.k == T_INT || x.k == T_FLT || no(neither);
    else if (x.k == T_SEQ) ok = (!(f & NOOWN) || allow(x.b, ANY & ~OWNED) || no(OWNER)) && restrict_(x.a, f);
    else if (x.k == T_FN) ok = !(f & NOFN) || no("a body can't be put in a container, compared or printed");
    else if (x.k == T_SOCK) ok = !(f & NOOWN) || no("a socket has one owner, so it can't be named, copied, dropped or put in a container. Leave it on the stack, and end it with close");
    else if (x.k != T_KIND) ok = restrict_(x.a, f) && restrict_(x.b, f);
    if (ok && x.shut) ty[t].passed |= (uint8_t)f; return ok; }
/* Takes t into the type of the variable v: 0 when v lies in it, 1 when nothing in t can change, and 2 otherwise */
static int adjust(int v, int t) { step(); t = find(t); Ty x = ty[t]; if (t == v) return 0; if (x.shut) return 1; if (open_(x)) { ty[t].met |= v < t || ty[v].met; if (x.lvl > ty[v].lvl) ty[t].lvl = ty[v].lvl; return 2; }
    int a = x.a ? adjust(v, x.a) : 1, b = a && x.b ? adjust(v, x.b) : 1; if (!a || !b) return 0; if (a == 1 && b == 1 && x.k != T_OWN && x.k != T_REF && !(x.k == T_KIND && x.flags & OWNED)) { /* those get a region in each copy */ ty[t].shut = 1; return 1; } return 2; }
static int bind_var(int v, int t) { Ty x = ty[v], y = ty[t];
    /* A word's variable for the rest of the stack is newer than that stack. While nothing older took it in, it can't lie in the stack, and has no level to pass on, so a call doesn't walk everything below it. */
    if (y.k == S_EXT && t < v && !x.met && x.lvl == lvl && !x.flags) { ty[v].to = t; return 1; } if (!is_settled(v)) return 0;
    if (!adjust(v, t)) return no(y.k == T_FN || y.k == S_EXT ? "the type would contain itself. A body with a name runs at one stack depth" : "the type would contain itself. Name it with type, and use that name in the effect of the word that makes it");
    if (!restrict_(t, x.flags)) return 0; ty[v].to = t; return 1; }
static int unify(int a, int b);
/* Which field of a record or an either differs, and how, however deep it lies. */
static int in_field(int s, int a, int b) { static char w[2][1024]; static int k; if (!viol && (is(a, T_REC) || is(a, T_TAG)) && is(b, ty[find(a)].k)) return 0; char *o = w[k ^= 1]; const char *v = viol;
    if (v) snprintf(o, 1024, "in '%s: %.900s", syms[s], v); else snprintf(o, 1024, "in '%s: %.400s is not %.400s", syms[s], str_of(a), str_of(b)); return no(o); }
static int lacks(int e) { static char w[300]; if (!viol) { snprintf(w, sizeof w, "only one of them has '%.200s", syms[ty[e].sym]); viol = w; } return 0; }
/* Each field of a takes the first of its name that is left of b's. With gives a field twice until the second pass refuses it. What only one of them has goes to the rest of the other */
static int unify_rows(int a, int b) { int f[2][256], n[2] = {0}, t[2], only[2] = {0}, lo = 0;
    FOR(k, 2) for (t[k] = find(k ? b : a); ty[t[k]].k == R_EXT; t[k] = find(ty[t[k]].b)) { if (n[k] == 256) return no("a record of more than 256 fields"); f[k][n[k]++] = t[k]; }
    FOR(i, n[0]) { int s = ty[f[0][i]].sym, j = lo; while (j < n[1] && ty[f[1][j]].sym != s) j++; if (j == n[1]) { f[0][only[0]++] = f[0][i]; continue; }
        int g = f[1][j]; for (; j > lo; j--) f[1][j] = f[1][j-1]; f[1][lo++] = g; int x = ty[f[0][i]].a, y = ty[g].a; if (!unify(x, y) && !in_field(s, x, y)) return 0; }
    only[1] = n[1] - lo; if (find(t[0]) != t[0] || find(t[1]) != t[1]) return unify_rows(a, b); if (!only[0] && !only[1]) return unify(t[0], t[1]);
    int both = only[0] && only[1] ? var() : 0, bad = 0;
    FOR(k, 2) if (only[k]) { if (ty[t[!k]].k != T_VAR || t[0] == t[1]) { bad = bad ? bad : f[k][k ? lo : 0]; continue; } int r = both ? both : t[k]; for (int i = only[k]; i--; ) { int e = f[k][(k ? lo : 0) + i]; r = rext(ty[e].sym, ty[e].a, r); } if (!bind_var(t[!k], r)) return 0; } return !bad || lacks(bad); }
static int unify_kinds(int a, int b) { Ty x = ty[a], y = ty[b]; int m = x.flags & y.flags; if (!m) return kind_no(x.flags, y.flags); if (m == SLOTS && x.sym >= 0 && y.sym >= 0 && x.sym != y.sym) return no("how many slots is part of the type"); if (x.r && y.r && !meet(x.r, y.r, 1)) return 0;
    if (!open_(y) || (open_(x) && a > b)) { int t = a; a = b; b = t; Ty z = x; x = y; y = z; } /* b goes into a */
    if (!open_(y)) return 1; if (!is_settled(b) || (open_(x) && m != x.flags && !is_settled(a))) return 0;
    if (open_(x)) { ty[a].flags = (uint8_t)m; if (y.lvl < x.lvl) ty[a].lvl = y.lvl; } ty[b].to = a; return 1; }
typedef struct { Nodes *x; struct Val *env; } Body; static Body *written; static int nwritten = 1, cwritten; /* the bodies of the second pass. A T_FN's sym is its place here */
static int unify(int a, int b) { step(); a = find(a); b = find(b); if (a == b) return 1; Ty x = ty[a], y = ty[b];
    if (x.k == T_VAR && (y.k != T_VAR || a > b)) return bind_var(a, b); if (y.k == T_VAR) return bind_var(b, a); if (x.k == R_EXT || y.k == R_EXT) return unify_rows(a, b);
    if (x.k != y.k) { if (x.k == T_OWN && is(fields_of(a), y.k)) { if (!unify(ty[fields_of(a)].a, y.a)) return 0; if (!comparing) ty[b].to = a; /* that would give b the region of a */ return 1; } if (y.k == T_OWN && x.k != T_OWN) return unify(b, a);
        if (x.k + y.k == T_INT + T_BOOL) return no("an int is not a bool: compare it, as in n 0 neq, and b (1) (0) if makes an int of a bool. and, or and not take bools, and band and bor take ints");
        return x.k + y.k == T_INT + T_FLT && x.k != T_BOOL ? no("an int is not a float: itof makes a float of an int, and ftoi an int of a float") : 0; }
    switch (x.k) { case S_EXT: if (x.sym != y.sym) ty[a].sym = ty[b].sym = 0; /* fall through */
    case T_SEQ: return unify(x.b, y.b) && unify(x.a, y.a); case T_REC: case T_TAG: return unify(x.a, y.a); case T_KIND: return unify_kinds(a, b);
    case T_FN: if (!elab) return unify(x.a, y.a) && unify(x.b, y.b); return (written[x.sym].x == written[y.sym].x && written[x.sym].env == written[y.sym].env) || no("two different bodies meet, and which one runs must be known before the program starts");
    case T_OWN: return x.lvl == y.lvl ? !ty[x.lvl].passed || meet(x.r, y.r, 0) : no("these two types have different names"); case T_REF: return meet(x.r, y.r, 0) && unify(x.a, y.a);
    case T_SOCK: return no("a listener takes clients with accept, and a socket sends and receives"); default: return 1; } }
static const char *why(void) { static char b[1100]; snprintf(b, sizeof b, "%s%.1000s", viol ? ".\n   " : "", viol ? viol : ""); return b; }
static void want(int got, int need, const char *who) { viol = NULL; nshown = 0; if (!unify(got, need)) { const char *v = why(), *n = str_of(need), *g = str_of(got); if (viol && strlen(n) + strlen(g) > 800) err("%s: the two types are not the same: %s", who, viol); err("%s: expected %s, got %s%s", who, n, g, v); } }
static void only(int t, int f, const char *who) { viol = NULL; if (!restrict_(t, f)) err("%s: got %s, but %s.", who, str_of(t), viol); }
/* What is open and newer than this level can be another thing at each use. Gives whether nothing in t can change, which is then shut. What holds a region is not, as each copy gets one of its own */
static int gen(int t) { step(); t = find(t); Ty x = ty[t]; if (!t || x.shut) return 1; if (open_(x)) { if (x.lvl > lvl && x.lvl != GEN) ty[t].lvl = GEN; return 0; } int a = gen(x.a), b = gen(x.b); return ty[t].shut = a && b && x.k != T_OWN && x.k != T_REF && !(x.k == T_KIND && x.flags & OWNED); }

/* ---- names ----
   The first walk resolves each name once, since a name is never rebound: now holds what each symbol names where the walk is, and scope the names
   that it must forget on the way out. The second walk has a Val for what a name stands for there. Outside of all bodies it lies in the Bind, and inside on a chain. */
typedef struct Val Val; struct Val { Bind *b; Val *next, *env; Nodes *body; int t, slot, inst, stamp, known, reads, fixed, fns; I k; }; /* fixed: k is its value. known: the symbol that it is, and 1 */
struct Bind { int sym, at, prelude, prim, t, known, self, mono, twice; /* mono: no call of a word changes its type. twice: a type in its effect is TWICE */ Nodes *sig; Nodes *body, *type, *in; /* the brackets that hold its effect */ Val *val; };
static struct { Bind *b; int own; } *scope; static int nscope, cscope, nfile, stamps; static Bind **now_; static int cnow; /* nfile: how many names there were before those of this file */
static Bind **now(int s) { if (s >= cnow) { int c = cnow; now_ = more(now_, sizeof *now_ * (cnow = 2*s + 64)); memset(now_ + c, 0, sizeof *now_ * (cnow - c)); } return &now_[s]; }
static int is_prim(int s) { Bind *b = *now(s); return b && b->prim; }
static void enter(Bind *b, int own) { GROW(scope, nscope, cscope); scope[nscope].b = b; scope[nscope++].own = own; *now(b->sym) = b; }
static void leave(int to) { while (nscope > to) *now(scope[--nscope].b->sym) = NULL; }
/* ---- platforms ----
   The words that reach outside of a program, by what they reach. A file has those of the platforms that it asks for, as it has the names of what it imports, and their names are free in every other.
   NOTE: So the first lines of a file say what it can touch, and --show says it of all that a program imports. Alternative: every word everywhere. Each name is then taken from every program.
   NOTE: They are all in this file. Alternative: a platform of C that is loaded, as Roc has it. The run time trusts each type that the checker proves, so a wrong one there damages memory instead of giving an error. */
static const char *platforms[][2] = { { "", "" }, { "terminal", "args read-line exit out say print warn" }, { "files", "read read-at write ls delete make-dir file-info" }, { "process", "command env-var" },
    { "clock", "millis sleep datetime posix posix-local" }, { "net", "listen accept connect connect-tls recv send close" }, { "window", "event rect play queued clear events" }, { "entropy", "entropy" }, { NULL, NULL } };
static Bind **world; static int nworld, cworld; /* the words of all platforms */
static int platform_of(const char *w) { size_t n = strlen(w); for (int i = 1; platforms[i][0]; i++) for (const char *p = platforms[i][1]; p; p = strchr(p, ' ') ? strchr(p, ' ') + 1 : NULL) if (!strncmp(p, w, n) && (!p[n] || p[n] == ' ')) return i; return 0; }
/* who defined a name: in a line or a file, or by the language or a platform */
static const char *owner(Bind *b, int path) { static char q[2][PATH_MAX + 40]; static int turn; char *o = q[turn ^= 1]; int i = b->prelude ? platform_of(syms[b->sym]) : 0;
    snprintf(o, sizeof *q, i ? "by '%s platform" : b->prelude ? "by the language" : "in %s", i ? platforms[i][0] : path ? shown_path(file_at(b->at)) : place(b->at)); return o; }
static int among(const char *w, const char *all) { char t[140]; snprintf(t, sizeof t, " %s ", w); return strstr(all, t) != NULL; }
static Bind *define(int s) { Bind *o = *now(s); const char *w = syms[s], *sign = w + (w[0] == '-'); int form = (w[0] && strchr(".=#", w[0]) && w[1]) || among(w, " ask case def slots of effect type import platform ");
    if (!w[0] || w[0] == '\'' || (*sign >= '0' && *sign <= '9')) err("'%s can't be a name: %s", w, !w[0] ? "it has no letters" : w[0] == '\'' ? "it would read as a symbol" : "it would read as a number");
    if (o || form) err("'%s' is already defined%s%s. Names are never rebound; pick another", w, form || o->prelude || file_at(o->at) ? " " : "", form ? "by the language" : o->prelude || file_at(o->at) ? owner(o, 0) : "");
    Bind *b = calloc(1, sizeof *b); b->sym = s; b->at = user_at; b->prelude = prelude_on; enter(b, 1); return b; }
/* a name of another file or of a platform joins those of this one */
static void bring(Bind *v) { Bind *o = *now(v->sym); if (o == v) return; if (o) err("'%s' is defined twice for this file: %s, and %s. Names are never rebound, so one of them needs another", syms[v->sym], owner(v, 1), owner(o, 0)); enter(v, 0); }

/* ---- types as written in an effect ---- */
static struct { struct { int name, t, flags; } nm[65]; struct { int t, flags, takes; } kinds[64]; int n, nk, twice; } says_; /* the names of an effect and its kinds of container, to see that a body takes each of them */ static struct { char *of; int region, piles, refs; } reg[128]; static struct { int region, kind; char *of; } pst[64];
/* Whether a word with this effect can have a frame: loose is 1 while tsig looks, and 2 once it can't. 0: it must, as it calls itself */
static int loose;
#define FRAMELESS(...) do { if (!loose) err(__VA_ARGS__); loose = 2; } while (0)
static int nreg, nregion, npst, npile, claiming, in_type, in_body, side_; /* claiming: the effect is of a body, whose piles and refs are those that it was found to have. in_type: the T_OWN whose text this is */
static const char *grows(int k) { return k == PACK ? "pack" : k == STACK ? "stack" : "pile"; }
static int flex(int t) { if (!claiming) ty[t].lvl = GEN; return t; }
/* In an effect, a ref points into the pile there whose elements have its type. With no such pile, it points into one that only the caller knows. */
static int region_for(int t, int pile) { if (in_type) return SELF; if (claiming) return 0; if (nregion == 64) err("more than 64 piles in one effect, with the kinds of refs that no pile there holds"); const char *k = str_of(t); int i = 0; while (i < nreg && strcmp(reg[i].of, k)) i++;
    if (i == nreg) { reg[nreg].of = strdup(k); reg[nreg].region = ++nregion; reg[nreg].piles = reg[nreg].refs = 0; nreg++; } if (!pile) { reg[i].refs = 1; return -reg[i].region; } return reg[i].piles++ ? -++nregion : -reg[i].region; }
/* The nth pile that a word gives back is the nth it took. */
static int sigpile(int t, int k) { if (claiming || in_type) return kind(k); int n = npile++; if (n == 64) err("more than 64 piles in one effect"); char *e = strdup(str_of(t)); if (n == npst) { pst[n].kind = k; pst[n].of = e; pst[n].region = region_for(t, 1); npst++; }
    if (pst[n].kind != k || strcmp(pst[n].of, e)) FRAMELESS("a word gives back its piles, stacks and packs in the order it took them, and here %s %s stands for %s %s", e, grows(k), pst[n].of, grows(pst[n].kind)); int q = kind(k); ty[q].r = pst[n].region; return q; }
static int tparse(Nodes *l, int *i);
/* What a name stands for in all of the effect: a type that the caller picks, or with more, the fields that a record may have beyond those written */
static int named(int s, int flags, int more_) { int key = more_ ? -1 - s : s, t; FOR(k, says_.n) if (says_.nm[k].name == key) { if (!side_) { says_.twice = 1; ty[says_.nm[k].t].flags |= TWICE; } return says_.nm[k].t; } t = flex(var_f((claiming || loose ? 0 : NOOWN|NOFN) | flags)); ty[t].sym = s; /* a claim leaves it to the body whether a pile may stand here */
    if (says_.n == 64) err("more than 64 type names"); says_.nm[says_.n].name = key; says_.nm[says_.n].flags = flags; says_.nm[says_.n++].t = t; return t; }
static int trow(Nodes *l) { int s[256], t[256], n = 0, r = rnil; for (int i = 0; i < l->n; ) { if (l->v[i].k != N_SYM) err("a record type is {'name type ...}"); int y = l->v[i++].sym; if (i == l->n) { if (in_type) err("'%s has no type here", syms[y]); r = named(y, 0, 1); break; }
        FOR(q, n) if (s[q] == y) err("'%s is in this type twice", syms[y]); if (n == 256) err("a record of more than 256 fields"); int q = n++, e = tparse(l, &i); for (; q && strcmp(syms[s[q-1]], syms[y]) > 0; q--) { s[q] = s[q-1]; t[q] = t[q-1]; } s[q] = y; t[q] = e; }
    while (n--) r = rext(s[n], t[n], r); return r; } /* by name, however written, since region_for compares types as text */
/* What a container may be, as an error or --show names it: list-or-slots. 0 when w names none.
   NOTE: Each container that a word takes is of a kind that its caller picks. One in what it gives, or in what a body of its takes or gives, is of the kind that the body makes it: [int container ([int container] [int])] [int] (apply)
   is true. Alternative: a name for a kind, so that an effect can say that two are of one. Only a word like eq needs it, and such a word says which kind it takes, or goes without an effect. In the types of the language's own words, a kind said twice is one. */
static int kinds_of(const char *w) { static const char *k[] = { "list", "pile", "stack", "slots", "pack", "packed" }; int m = 0, n = 0; if (!strcmp(w, "container")) return prelude_on ? ANY : 15;
    for (;; n++) { const char *or = strstr(w, "-or-"); size_t z = or ? (size_t)(or - w) : strlen(w); int i = 0; while (i < 6 && (strlen(k[i]) != z || strncmp(w, k[i], z))) i++; if (i == 6) return 0; m |= 1 << i; if (!or) return n ? m : 0; w = or + 4; } }
static int endless(int t, int in) { in = find(in); Ty x = ty[in]; if (x.k == T_OWN) return x.lvl == t; if (x.k == R_EXT) return endless(t, x.a) || endless(t, x.b); return (x.k == T_REC || x.k == T_TAG || (x.k == T_SEQ && kinds(in) == SLOTS)) && endless(t, x.a); } /* whether t is met again inside with no list between: such a value would have no end */
/* A type's name stands for what it was given, so each use of one with piles in it means new piles. */
static int tnamed(Node *n) { Bind *b = n->b ? n->b : (n->b = *now(n->sym)); const char *w = syms[n->sym]; if (!b || !b->type) err("'%s' is not a type", w); int t = b->self, i = 0;
    if (!t) { int self = says(b->type, b->sym), was = in_type; if (self) { t = b->self = mk(T_OWN, 0, 0); ty[t].sym = b->sym; ty[t].lvl = t; in_type = t; } int s = tparse(b->type, &i); in_type = was; if (i != b->type->n) err("'%s stands for more than one type", w); if (!self) return gen(s) ? b->self = s : s; /* one without piles and refs is the same type at each use */
        s = find(s); if (ty[s].k != T_REC && ty[s].k != T_TAG) err("'%s names itself, so it must be a record or an either", w); if (endless(t, ty[s].a)) err("'%s lies inside itself, so it would have no end. Put it in a list: %s list", w, w); only(ty[s].a, NOOWN|NOFN, w); ty[t].ex = s; }
    return t; }
static int tparse(Nodes *l, int *i) { /* one type: an atom, then list, pile or either after it */
    if (*i >= l->n) err("a type is missing"); Node *n = &l->v[(*i)++]; const char *w = n->k == N_WORD ? syms[n->sym] : ""; int t = -1, rec = 0; static const char *atoms[] = { "int", "bool", "float", "sym", "byte", "str", "socket", "listener" }; const int types[] = { tint, tbool, tflt, tsym, tbyte, 0, tsock, tlisten };
    if (n->k == N_SYM && in_type) err("a type that names itself can't have '%s, a type its user picks: every use of the name is the same type", syms[n->sym]);
    int num = in_type ? 0 : !strcmp(w, "number") ? NUM : prelude_on && !strcmp(w, "lane") ? LANED : 0; /* an int or a float, and the same one in all of the effect. lane: or slots of them */
    if (n->k == N_SYM || num) t = named(n->sym, num, 0);
    /* a body. What lies below what it takes is what the word was found to keep there */
    else if (n->k == N_BODY && after(&n->x, "ll") && n->x.n == 2) { if (!claiming) FRAMELESS("a word that calls itself can't take or give a body, and neither can a type"); int rest = flex(var()), s[2]; in_body++; FOR(k, 2) { s[k] = rest; for (int j = 0; j < n->x.v[k].x.n; ) { int e = tparse(&n->x.v[k].x, &j); s[k] = mk(S_EXT, s[k], e); } } in_body--; t = mk(T_FN, s[0], s[1]); }
    else if (n->k == N_REC) { t = mk(T_REC, trow(&n->x), 0); rec = 1; }
    else if (n->k == N_WORD) { FOR(k, 8) if (!strcmp(w, atoms[k])) t = k == 5 ? list(tbyte) : types[k]; if (t < 0) t = tnamed(n); }
    else err("a type is int, float, number, byte, bool, sym, str, 'a, {'name type}, or one of these with list, pile, stack, pack, packed, 4 slots, ref or either after it, or ([takes] [gives]), a body");
    for (int first = 1; ; ++*i, first = rec = 0) { Node *q = *i < l->n ? &l->v[*i] : NULL; w = q && q->k == N_WORD ? syms[q->sym] : ""; int p = !strcmp(w, "pile") ? PILE : !strcmp(w, "pack") ? PACK : !strcmp(w, "stack") ? STACK : 0, k = p ? sigpile(t, p) : 0;
        if (first && is(t, T_OWN) && (t == in_type || ty[ty[t].lvl].passed)) { int o = mk(T_OWN, 0, 0), r = k && p != STACK && !claiming && !in_type ? ty[k].r : region_for(t, 0); ty[o].sym = ty[t].sym; ty[o].lvl = ty[t].lvl; ty[o].r = r; ty[in_type].passed |= ty[ty[t].lvl].passed; t = o; }
        if (p) t = seq(t, k); else if (q && q->k == N_SLOTS) t = seq(t, slots(q->i)); else if (!strcmp(w, "list")) t = list(t); else if (!strcmp(w, "packed")) t = seq(t, kind(PACKED)); else if (!strcmp(w, "either") && rec) t = mk(T_TAG, ty[t].a, 0);
        else if (!strcmp(w, "ref")) { only(t, NOOWN|NOFN, "ref"); ty[in_type].passed = 1; int r = region_for(t, 0); t = mk(T_REF, t, 0); ty[t].r = r; }
        else { int m = *w ? kinds_of(w) : 0; if (!m) return t; if (prelude_on) { int key = INT_MAX - q->sym; k = 0; FOR(j, says_.n) if (says_.nm[j].name == key) k = says_.nm[j].t; if (!k) { says_.nm[says_.n].name = key; says_.nm[says_.n++].t = k = flex(kind(m)); } t = seq(t, k); continue; }
            if (in_type) err("a type that names itself can't have %s, a choice of its user: every use of the name is the same type", w); if (!claiming) FRAMELESS("a word that calls itself says which container it takes, and %s names more than one", w);
            k = flex(kind(m)); if (says_.nk == 64) err("more than 64 kinds of container in one effect"); says_.kinds[says_.nk].t = k; says_.kinds[says_.nk].flags = m; says_.kinds[says_.nk++].takes = !side_ && !in_body; t = seq(t, k); } } }
static int tsig(Nodes *effect, int s) { says_.n = nreg = nregion = npst = nshown = says_.nk = says_.twice = 0; int rest = flex(var()), t[2], n[2];
    FOR(k, 2) { npile = 0; side_ = k; Nodes *l = &effect->v[k].x; t[k] = rest; for (int i = 0; i < l->n; ) { int e = tparse(l, &i); t[k] = mk(S_EXT, t[k], e); } n[k] = npile; }
    if (n[0] != n[1]) FRAMELESS("'%s takes %d piles and gives %d; a word with an effect gives back each pile it takes", syms[s], n[0], n[1]); FOR(i, nreg) { if (reg[i].piles > 1 && reg[i].refs) FRAMELESS("this word takes two piles of %s, so which one a ref points into isn't known. Take one of them", reg[i].of); free(reg[i].of); }
    int f = mk(T_FN, t[0], t[1]); gen(f); return f; }
/* ---- the words ----
   Each word of the language that is no slap text: its name, and its type as an effect says it. A word without a type has code of its own in prim. */
#define CAN_PUT "'a pile-or-stack-or-slots"
#define OR_NO(t) "{'ok " t " 'no str} either"
#define AT_PLACE(t) "{'ok " t " 'no {'of int 'place int}} either"
#define DAY "{'year int 'month int 'day int 'hour int 'minute int 'second int 'weekday int 'yearday int 'dst bool}"
#define WORDS(X) X(SWAP, "swap", "") X(DIP, "dip", "") X(APPLY, "apply", "") X(IF, "if", "") X(WHILE, "while", "") X(EACH, "each", "") X(FAIL, "fail", "") X(BUILD, "build", "") X(PILE, "pile", "") X(STACK, "stack", "") X(PACK, "pack", "") \
    X(LET, "let", "") X(AT, "at", "") X(EDIT, "edit", "") X(SET, "set", "") X(WITH, "with", "") X(TAG, "tag", "") X(CLOSE, "close", "") X(EQ, "eq", "") X(TRUE, "true", "[] [bool]") X(FALSE, "false", "[] [bool]") \
    X(PUSH, "push", "['a pile-or-stack-or-slots-or-pack 'a] ['a pile-or-stack-or-slots-or-pack]") X(PUSHREF, "push-ref", "['a pile-or-pack 'a] ['a pile-or-pack 'a ref]") X(POUR, "pour", "['a pile-or-stack 'a stack-or-pile int int] ['a pile-or-stack 'a stack-or-pile]") \
    X(EMPTY, "empty", "['a stack-or-slots] ['a stack-or-slots]") X(POP, "pop", "['a stack-or-slots] ['a stack-or-slots {'ok 'a 'no {}} either]") X(COUNT, "count", "['a container] ['a container int]") X(PEEK, "peek", "['a list-or-pile-or-stack-or-slots int] ['a list-or-pile-or-stack-or-slots " AT_PLACE("'a") "]") \
    X(PUT, "put", "[" CAN_PUT " 'a int] [" CAN_PUT " " AT_PLACE("{}") "]") X(SLICE, "slice", "['a list int int] ['a list]") X(VIEW, "view", "['a pile-or-pile] ['a pile-or-pile 'a list]") X(REF, "ref", "['a list-or-pile int] ['a list-or-pile " AT_PLACE("'a ref") "]") X(LOAD, "load", "['a ref] ['a]") X(STORE, "store", "['a 'a ref] []") \
    X(AND, "and", "[bool bool] [bool]") X(OR, "or", "[bool bool] [bool]") X(BELOW, "below", "[number slots-or-slots number slots-or-slots] [bool slots-or-slots]") X(PICK, "pick", "[bool slots-or-slots 'a slots-or-slots 'a slots-or-slots] ['a slots-or-slots]") \
    X(ADD, "add", "[lane lane] [lane]") X(SUB, "sub", "[lane lane] [lane]") X(MUL, "mul", "[lane lane] [lane]") X(DIV, "div", "[number number] [number]") X(MOD, "mod", "[int int] [int]") X(BAND, "band", "[int int] [int]") X(BOR, "bor", "[int int] [int]") X(BXOR, "bxor", "[int int] [int]") \
    X(SHL, "shl", "[int int] [int]") X(SHR, "shr", "[int int] [int]") X(LT, "lt", "[number number] [bool]") X(GE, "ge", "[number number] [bool]") X(ATAN2, "atan2", "[float float] [float]") X(NEG, "neg", "[number] [number]") \
    X(ITOF, "itof", "[int] [float]") X(FTOI, "ftoi", "[float] [int]") X(SQRT, "sqrt", "[float] [float]") X(EXP, "exp", "[float] [float]") X(LOG, "log", "[float] [float]") X(ITOB, "itob", "[int] [byte]") X(BTOI, "btoi", "[byte] [int]") X(FBITS, "float-bits", "[float] [int]") X(BITSF, "bits-float", "[int] [float]") \
    X(SHOW, "show", "['a] [str]") X(WRITE, "write", "[str str] [" OR_NO("{}") "]") X(READ, "read", "[str] [" OR_NO("str") "]") X(READAT, "read-at", "[str int int] [" OR_NO("str") "]") X(LS, "ls", "[str] [" OR_NO("str list") "]") X(DELETE, "delete", "[str] [" OR_NO("{}") "]") X(MAKEDIR, "make-dir", "[str] [" OR_NO("{}") "]") \
    X(FILEINFO, "file-info", "[str] [" OR_NO("{'size int 'changed int 'dir bool}") "]") X(COMMAND, "command", "[str list str int] [" OR_NO("{'code int 'out str 'err str}") "]") X(ENVVAR, "env-var", "[str] [{'ok str 'no {}} either]") X(READLINE, "read-line", "[] [{'ok str 'no {}} either]") X(ARGS, "args", "[] [str list]") X(EXIT, "exit", "[int] []") \
    X(STRFLT, "str-float", "[str] [{'ok float 'no {}} either]") X(UTF8, "str-utf8", "[str] [{'ok str 'no int} either]") X(MILLIS, "millis", "[] [int]") X(POSIX, "posix", "[] [int]") X(SLEEP, "sleep", "[int] []") X(DATETIME, "datetime", "[] [" DAY "]") X(CALENDAR, "calendar", "[int int int] [" DAY "]") X(POSIXUTC, "posix-utc", "[int] [" DAY "]") X(POSIXLOCAL, "posix-local", "[int] [" DAY "]") \
    X(UTCPOSIX, "utc-posix", "[int int int int int int] [int]") X(ENTROPY, "entropy", "[int] [str]") X(EVENT, "event", "[] [{'ok {'tick int 'keydown int 'keyup int 'text str 'mousedown {'x int 'y int} 'mouseup {'x int 'y int} 'mousemove {'x int 'y int} 'resize {'w int 'h int}} either 'no {}} either]") X(RECT, "rect", "[int int int int int] []") \
    X(PLAY, "play", "[int str] []") X(QUEUED, "queued", "[] [int]") X(CONNECT, "connect", "[str int] [" OR_NO("socket") "]") X(TLS, "connect-tls", "[str int] [" OR_NO("socket") "]") X(LISTEN, "listen", "[int] [" OR_NO("listener") "]") X(ACCEPT, "accept", "[listener] [listener " OR_NO("socket") "]") \
    X(RECV, "recv", "[socket int] [socket " OR_NO("str") "]") X(SEND, "send", "[socket str] [socket " OR_NO("{}") "]")
#define X(id, name, type) P_##id,
enum { P_NONE, WORDS(X) I_CONST, I_STR, I_NAME, I_LIST, I_REC, I_SLOTS, I_CASE, I_SCOPE, I_CALL };
#undef X
#define X(id, name, type) { name, type },
static const char *words[][2] = { { "", "" }, WORDS(X) { NULL, NULL } };
#undef X
static int word_types[I_CONST];
static void read_types(void) { FOR(p, I_CONST) if (*(src = words[p][1])) { Nodes l = parse(0); word_types[p] = tsig(&l, 0); } }

/* ---- the plan: what the second pass leaves for the code writer ----
   s0 and s1 are the stack before and after, n how many values the word takes. from: how many types there were before, so a place on a later stack that is
   newer was left or touched by this code. The rest differs from word to word. */
typedef struct IR IR; typedef struct { IR **v; int n, c; } IRs;
/* regions: how many there were before. when: the time by clock_. inner: the stacks that its bodies raise, frees: those that it gives back at each end, up: those that stay raised. low: the oldest region that it stores a list or a ref into */
struct IR { int p, s0, s1, n, from, regions, when, a, b, t, at, who, done, stop, low; U inner, frees, up; I i; char *w; Val *v; IRs x, y; IRs *cl; int ncl; int *cs; };
static IRs *out; static int cur, dead, nest, who; static U used; static Val *env; /* who: the word that the walk is at. used: the stacks of the open piles */
static int show_, shell_, headless, windows; /* shell_: names lie at one place from line to line. windows: this run may ask for a window */
static Nodes *brackets; static int since; /* the regions from here on were made in the body being walked */
static int live; /* how many words with an effect the program runs, once the words that nothing calls are planned */
static Val *planning; static Val **defs; static int ndefs, cdefs; /* the words that the second pass met: those with an effect, and those outside of all brackets */
enum { LANES = 32 }; static int lane_kind[LANES], lane_of_region(int r);
static IR *emit(int p, int s0) { static IR none; if (!elab) return &none; IR *r = calloc(1, sizeof *r); r->p = p; r->s0 = s0; r->s1 = cur; r->at = user_at; r->who = who; r->from = nty; r->regions = nrg; r->when = clock_; GROW(out->v, out->n, out->c); out->v[out->n++] = r; return r; }
static int pop(const char *w) { cur = find(cur); if (ty[cur].k == T_VAR) { int r = var(), t = var(); ty[r].lvl = ty[t].lvl = ty[cur].lvl; ty[r].met = ty[cur].met; int e = mk(S_EXT, r, t); ty[cur].to = e; cur = e; }
    if (ty[cur].k != S_EXT) err("%s needs another value, but the stack is empty here", w); int t = ty[cur].b; cur = find(ty[cur].a); return t; }
static void push(int t) { cur = mk(S_EXT, cur, t); }
/* A place on the stack knows the symbol that lies there when it was written right here: its sym is that symbol and 1. Where two ways
   meet with different ones, neither is known. A body is checked before any call of it, so it knows nothing of what it takes. */
static int known(void) { int c = find(cur); return ty[c].k == S_EXT ? ty[c].sym : 0; }
static int cell(int s, int i) { for (s = find(s); i--; ) s = find(ty[s].a); return ty[s].b; } /* the type i places below the top of s */
static void clash(const char *f, int a, int b, const char *w) { nshown = 0; viol = NULL; if (!unify(b, a)) { const char *v = why(); err(f, w, str_of(a), str_of(b), v); } }
/* The stack s, where another way to it, t, touched more of what was there before: those places are made anew on s too, so that each is newer than from */
static int anew(int s, int down, int from) { s = find(s); if (s <= down || ty[s].k != S_EXT) return s; int below = anew(ty[s].a, down, from); if (s >= from && below == find(ty[s].a)) return s; int q = mk(S_EXT, below, ty[s].b); ty[q].sym = ty[s].sym; return q; }
static int renew(int s, int t, int from) { t = find(t); if (!elab || t < from) return s; while (ty[t].k == S_EXT && t >= from) t = find(ty[t].a); return anew(s, t, from); }
static void bodies(int from) { for (; from < nscope; from++) { Bind *b = scope[from].b; if (scope[from].own && b->sig && !b->body) { user_at = b->at; err("'%s has an effect but no body", syms[b->sym]); } } }
static void walk(Nodes *l);
#define LEFT_OPEN "%s ends with a %s it made still open. Finish it with build in the same body"
static void still_open(U before, const char *w) { U m = used & ~before; if (m && !dead) err(LEFT_OPEN, w, grows(lane_kind[__builtin_ctzll(m)])); }
static void plan(Nodes *l, Val *e, IRs *to) { IRs *o = out; Val *e0 = env; int s = since; since = nrg; out = to; env = e; nest++; walk(l); nest--; env = e0; out = o; since = s; }
static void run(int f, IRs *to, const char *w) { f = find(f); U u = used; if (elab) { if (ty[f].k != T_FN) err("%s: which body runs here isn't known before the program starts", w); Body b = written[ty[f].sym]; plan(b.x, b.env, to); still_open(u, "this body"); return; }
    int o = var(); if (ty[f].k == T_FN) { clash("%s: its body takes %s, but the stack is %s%s", ty[f].a, cur, w); cur = find(ty[f].b); } else { want(f, mk(T_FN, cur, o), w); cur = find(o); } }
static int infer(Nodes *l) { int d = dead, c = cur, in = var(); cur = in; walk(l); int f = mk(T_FN, in, cur); cur = c; dead = d; return f; }
static int body_of(Nodes *x) { if (!elab) { int from = nty, f = infer(x); for (int s = find(ty[f].b); ty[s].k == S_EXT; s = find(ty[s].a)) { int k = find(ty[find(ty[s].b)].b); if (k >= from && ty[k].k == T_KIND && ty[k].sym == -2) err(LEFT_OPEN, "this body", grows(ty[k].flags)); } return f; } GROW(written, nwritten, cwritten); written[nwritten] = (Body){ x, env }; int f = mk(T_FN, 0, 0); ty[f].sym = nwritten++; return f; }
/* Whether a value can lead to what the bits of m say: 1 memory made while it was made, as a list, a ref and a body can, 2 an open pile, 4 a socket, 8 a body, 16 a ref, 32 a type that nothing says yet */
static int holds(int t, int m) { step(); t = find(t); Ty x = ty[t]; if (!t) return 0; if (x.k == T_SEQ) { int k = kinds(t); return (k == SLOTS ? 0 : k & OWNED ? m & 2 : m & 1) || (m != 8 && holds(x.a, m)); /* a container holds no body */ } return x.k == T_FN ? m & 9 : x.k == T_REF || x.k == T_OWN ? m & 17 : x.k == T_SOCK ? m & 4 : x.k == T_VAR ? m & 32 : x.k != T_KIND && (holds(x.a, m) || holds(x.b, m)); }
/* Whether a TWICE type in the effect's type s holds an open pile or a ref in t, or is not known there yet. Two values of it may then point into two piles, which one type can't say */
static int doubled(int s, int t) { step(); s = find(s); t = find(t); Ty x = ty[s]; if (x.k == T_VAR) return x.flags & TWICE && holds(t, 2|16|32); if (is(t, T_VAR)) return 1; if (x.k == R_EXT) { int q = t; while (ty[q].k == R_EXT && ty[q].sym != x.sym) q = find(ty[q].b); return ty[q].k != R_EXT || doubled(x.a, ty[q].a) || doubled(x.b, t); }
    if (x.k == T_REC || x.k == T_TAG) t = fields_of(t); return ty[t].k == x.k && (x.k == T_SEQ || x.k == T_REF || x.k == T_REC || x.k == T_TAG) && doubled(x.a, ty[t].a); }
#define NOT_MADE "build can only finish a pile, a stack or a pack made in the same body"
/* What build gives for what its body left: each pile it owns becomes a list, and each pack a packed. */
static int finish(int t) { t = find(t); Ty x = ty[t]; if (x.k == T_SEQ) { int k = find(x.b), m = ty[k].flags; if (!(m & OWNED)) return t; if (m & (m - 1)) err(NOT_MADE);
        if (elab) { int r = rfind(ty[k].r); if (r < since) err(NOT_MADE); rg[r].bits ^= OPEN|SHUT; rg[r].shut = ++clock_; used &= ~((U)1 << lane_of_region(r)); } return seq(x.a, kind(m == PACK ? PACKED : LIST)); }
    if (x.k == T_REC) { int f[256], n = 0, r = find(x.a); for (; ty[r].k == R_EXT; r = find(ty[r].b)) { if (n == 256) err("a record of more than 256 fields"); f[n++] = r; } only(r, NOOWN, "build"); while (n--) { int e = finish(ty[f[n]].a); r = rext(ty[f[n]].sym, e, r); } return mk(T_REC, r, 0); }
    if (x.k == T_TAG && lone(t) && holds(t, 2)) { int r = find(x.a); unify(ty[r].b, rnil); int e = finish(ty[r].a); return mk(T_TAG, rext(ty[r].sym, e, rnil), 0); } only(t, NOOWN, "build"); return t; }
static int *region_lane, cregion_lane; static int lane_of_region(int r) { return region_lane[rfind(r)]; }
static int lane(void) { int l = 0; while (used >> l & 1) l++; if (l == LANES) err("more than %d piles are open at once", LANES); return l; }
/* The name that a word takes from the stack. NOTE: It must be known before the program runs, since a record's type holds its names.
   Alternative: look a field up while it runs. A record is then a table, and each of its fields costs a search. */
static int name_of(const char *w) { int s0 = cur, k = known(), t = is(cur, S_NIL) ? 0 : pop(w); if (!t || (!is(t, T_SYM) && !is(t, T_VAR))) err("%s needs a 'name before it", w); if (!k) err("%s: which name this is must be known before the program runs, and this one comes from a call or a choice. Write it here, as in: 'x %s", w, w);
    if (elab && out->n && out->v[out->n-1]->p == I_CONST) out->n--; else if (elab) { Val *v = calloc(1, sizeof *v); v->t = tsym; emit(P_LET, s0)->v = v; } return k - 1; }
static int rec(int s, int t, int rest) { return mk(T_REC, rext(s, t, rest), 0); }
/* What a word or a body says of itself must hold for any type that its caller picks: once both are one, each name is still a type of its own, and each container as open as it says. */
static int general(void) { int ok = 1; viol = NULL; for (int i = 0; ok && i < says_.nk; i++) { int v = find(says_.kinds[i].t), m = ty[v].flags & 15; ok = m == says_.kinds[i].flags || kind_no(says_.kinds[i].flags & ~m, m); FOR(j, i) if (says_.kinds[i].takes && says_.kinds[j].takes && v == find(says_.kinds[j].t)) ok = no("each container in an effect may be of another kind, and here two must be of one. Say which, as in int list, or leave the effect out"); }
    for (int i = 0; ok && i <= says_.n; i++) { int v = find(says_.nm[i].t); ok = ty[v].k == T_VAR ? ty[v].lvl < lvl ? no("the word's caller picks this type, so a name outside the word can't take it") : says_.nm[i].flags || !(ty[v].flags & (NUM|LANED)) || no(NUMBER) : ty[v].k == R_EXT && lacks(v); FOR(j, i) ok &= v != find(says_.nm[j].t); } return ok; }
static int said(Nodes *effect, int s) { claiming = 1; int t = tsig(effect, s); claiming = 0; says_.nm[says_.n].t = rest_of(ty[t].a); says_.nm[says_.n].flags = NUM; return t; }
/* The type of a body that says its effect. What it takes is known while it is read, since a type that names itself can't be found. s is the name that it gets, or 0.
   NOTE: A word with an effect outside of all brackets gets a frame, so it is compiled once for each set of types, and its effect is all that a caller knows of it. One that takes or gives a body, or gives a pile that it made, can't have one, and is written out at each call. Alternative: a mark for it, as an effect before the body. Who writes the word then has to know that it is long, and called often. */
static int claim(Nodes *effect, Nodes *body, int s) { lvl++; int t = said(effect, s), c = cur, d = dead; __typeof__(says_) kept = says_; cur = ty[t].a; walk(body); says_ = kept; int gave = cur, side = general(); cur = c; dead = d; nshown = 0; hide_rest = 1; const char *is_ = str_of(side ? gave : ty[t].a), *what = side ? "gives" : "takes", *v; hide_rest = 0;
    int ok = side && unify(gave, ty[t].b) && general(); lvl--; if (ok) { gen(t); return t; } v = viol; t = said(effect, s); nshown = 0; hide_rest = 1; viol = v; char w[160] = "this body"; if (s) snprintf(w, 160, "'%s", syms[s]); err("%s says that it %s %s, but it %s %s%s", w, what, str_of(side ? ty[t].b : ty[t].a), what, is_, why()); return 0; }

/* Gives the word b a frame if its effect allows one. What a name may stand for there is what the body was found to take, so a pile may stand where the body neither copies nor drops it. */
static void frame(Bind *b, Nodes *effect) { loose = 1; int t = tsig(effect, b->sym); if (loose == 1) { lvl++; t = inst(t); if (!unify(t, inst(b->t))) err("'%s: %s", syms[b->sym], viol); lvl--; gen(t); b->t = t; b->sig = effect; b->twice = says_.twice; } loose = 0; }
static Val *val(Bind *b) { Val *v = calloc(1, sizeof *v); v->b = b; v->env = env; v->inst = instn; v->stamp = ++stamps; if (nest) { v->next = env; env = v; } else b->val = v; return v; }
static Val *val_of(Bind *b) { Val *v = b->val; if (!v) for (v = env; v && v->b != b; ) v = v->next; return v; }

static int makes(IR *r);
static void prim(int p, Node *n) { const char *w = n->w ? n->w : words[p][0]; int s0 = cur; IR *r;
    switch (p) {
    case P_SWAP: { int kb = known(), b = pop(w), ka = known(), a = pop(w); push(b); ty[cur].sym = kb; push(a); ty[cur].sym = ka; emit(p, s0); break; }
    case P_APPLY: { IRs none = {0}; run(pop(w), elab ? out : &none, w); break; }
    case P_DIP: { int f = pop(w), a = pop(w); r = emit(p, s0); run(f, &r->x, w); r->b = cur; push(a); r->s1 = cur; break; }
    case P_IF: { int e = pop(w), t = pop(w); want(pop(w), tbool, "if's test"); int c = cur, d0 = dead; U u0 = used; r = emit(p, s0); r->a = c; run(t, &r->x, w); int c1 = cur, d1 = dead; U u1 = used; cur = c; dead = d0; used = u0; run(e, &r->y, w);
        clash("%s: one branch leaves %s and the other %s%s", c1, cur, w); if (!d1 && !dead) cur = renew(cur, c1, r->from); else if (dead) cur = c1; dead = dead && d1; if (!dead) used = d1 ? used : u1; cur = find(cur); r->s1 = cur; break; }
    /* NOTE: The second pass walks a loop's body twice, each time with piles and names of its own, and plans it from
       the second walk. So what a turn keeps for the next is checked as what it is by then: a pile that is a list, or
       a body whose names have new values. Alternative: one walk, and a stamp on each thing that a turn makes. Each
       kind of thing needs its own rule, and the one that is forgotten is a hole. A loop inside a first walk is walked
       once, so a body is walked once more for each loop around it, not twice as often. */
    case P_WHILE: case P_EACH: { static int first; int each = p == P_EACH, f = pop(w), q = pop(w), c = cur, e = var_f(NOOWN|NOFN), d0 = dead, twice = elab && !first, end = c; U u0 = used; if (each) want(q, seq(e, kind(LIST|SLOTS|PACKED)), w); r = emit(p, s0); r->a = c; r->i = q; r->t = e;
        for (int k = !twice; k < 2; k++) { first += twice && !k; later += twice && k; r->x = r->y = (IRs){0}; cur = c; dead = d0; used = u0;
            if (each) { push(e); run(f, &r->x, w); } else { run(q, &r->x, "while's test"); want(pop(w), tbool, "while's test"); r->b = end = cur; run(f, &r->y, "while's body"); }
            clash("%s: a turn starts with %s but ends with %s%s", c, cur, w); first -= twice && !k; later -= twice && k; }
        if (!each) r->t = cur; else r->b = cur; dead = d0; used = u0; cur = find(renew(end, each ? r->b : r->t, r->from)); r->s1 = cur; break; }
    /* NOTE: fail takes any value, so (fail) else stops on a 'no and shows its reason. Alternative: a word of its own for that. It costs a name, and hides the reason that a program could have answered. */
    case P_FAIL: { int a = pop(w); only(a, NOOWN|NOFN, w); r = emit(p, s0); r->a = makes(r) ? lane() : 0; cur = var(); dead = 1; break; }
    case P_PILE: case P_STACK: case P_PACK: { int m = p == P_PILE ? PILE : p == P_STACK ? STACK : PACK, k = kind(m), l = 0; ty[k].sym = -2; /* it was made here */ if (elab) { ty[k].r = region(OPEN | (m == PACK ? PACKY : 0)); l = lane(); GROW(region_lane, ty[k].r, cregion_lane); region_lane[ty[k].r] = l; lane_kind[l] = m; used |= (U)1 << l; } push(seq(var_f(NOOWN|NOFN), k)); emit(p, s0)->a = l; break; }
    case P_BUILD: { int f = pop(w), q = pop(w); if (is(q, T_VAR)) err("build needs its starting value right before it, as in: pile (...) build"); push(q); r = emit(p, s0); r->a = cur; run(f, &r->x, w); r->b = cur; clash("%s: its body was given %s but left %s%s", q, pop(w), w); r->t = q; push(finish(q)); r->s1 = cur; break; }
    case P_LET: { int y = name_of(w); s0 = cur; int k = known(), t = pop(w); char q[160]; snprintf(q, 160, !strcmp(w, "case") ? w : "'%s %s", syms[y], w); only(t, NOOWN, q); if (!elab) { Bind *b = n->made = define(y); b->t = t; b->known = k; b->mono = !lvl; break; }
        if (n->made->mono) want(t, copy_as(LEARNED, n->made->t), q); Val *v = val(n->made); v->t = t; v->known = k; emit(p, s0)->v = v; break; }
    case P_AT: { int y = name_of(w), t = var_f(NOOWN), rest = var_f(NOOWN); s0 = cur; want(pop(w), rec(y, t, rest), w); push(t); emit(p, s0)->i = y; break; }
    case P_EDIT: { int y = name_of(w); s0 = cur; int f = pop(w), t = var(), rest = var(), q = pop(w); want(q, rec(y, t, rest), w); int below = cur; r = emit(p, s0); r->i = y; push(t); r->a = cur; run(f, &r->x, w); r->b = cur; int g = pop(w), b = find(cur); below = find(below); while (b > below && ty[b].k == S_EXT) b = find(ty[b].a); r->n = b != below; /* it took what lies below the record */ r->t = q; push(rec(y, g, rest)); r->s1 = cur; break; }
    case P_SET: { int y = name_of(w); s0 = cur; int v = pop(w), rest = var(); want(pop(w), rec(y, var_f(NOOWN), rest), w); push(rec(y, v, rest)); emit(p, s0)->i = y; break; }
    case P_WITH: { int y = name_of(w); s0 = cur; int v = pop(w), rest = var(); want(pop(w), mk(T_REC, rest, 0), w); for (int in = find(rest); ty[in].k == R_EXT; in = find(ty[in].b)) if (ty[in].sym == y) err("with: the record has '%s already. set gives it another value", syms[y]); push(rec(y, v, rest)); emit(p, s0)->i = y; break; }
    case P_TAG: { int y = name_of(w); s0 = cur; int t = pop(w); push(mk(T_TAG, rext(y, t, var()), 0)); emit(p, s0)->i = y; break; }
    case P_EQ: { int b = pop(w), a = pop(w); comparing = 1; want(b, a, w); comparing = 0; only(a, NOOWN|NOFN, w); push(tbool); emit(p, s0)->n = 2; break; }
    case P_CLOSE: { int q = find(pop(w)); if (ty[q].k != T_SOCK && ((elab && !live) || ty[q].k != T_VAR)) want(q, tsock, w); /* or a listener: the second pass knows, unless nothing calls the word */ emit(p, s0)->n = 1; break; }
    default: {
#ifdef __EMSCRIPTEN__
        if (p == P_READLINE || p == P_SLEEP) err("'%s' is not in the wasm build: a page has no stdin, and may not wait", w);
#endif
        int f = inst(word_types[p]), a[6], need[6], m = 0, o = find(ty[f].a), low = 0; for (; ty[o].k == S_EXT; o = find(ty[o].a)) need[m++] = ty[o].b; FOR(i, m) a[i] = pop(w);
        /* the container first, and then from the top */
        if (m && is(need[m-1], T_SEQ) && !is(need[0], T_SEQ)) { want(a[m-1], need[m-1], w); low = 1; } FOR(i, m - low) want(a[i], need[i], w);
        int gives[3], g = 0; for (o = find(ty[f].b); ty[o].k == S_EXT; o = find(ty[o].a)) gives[g++] = ty[o].b; while (g--) push(gives[g]);
        if (p == P_TRUE || p == P_FALSE) { emit(I_CONST, s0)->i = p == P_TRUE; break; } r = emit(p, s0); r->n = m; if (!elab) { if (p == P_EXIT) { cur = var(); dead = 1; } break; } r->a = makes(r) ? lane() : 0;
        int box = m ? a[m-1] : 0, pile = box && is(box, T_SEQ) ? ty[find(ty[find(box)].b)].r : 0; if (p == P_PUT) mark_pile(pile, CHANGED, w); if (p == P_VIEW) mark_pile(pile, VIEWED, w);
        if (p == P_PUSHREF || p == P_REF) { viol = NULL; if (!meet(rmap[0], pile ? pile : region(SHUT), 0)) err("%s: %s", w, viol); }
        /* NOTE: A ref's region says which pile it points into, so storing through a ref into some other pile, or into a finished list, is refused before the program runs. Alternative: store takes the pile and compares addresses. */
        if (p == P_STORE) { int t = rfind(ty[find(a[0])].r), b = rg[t].bits; const char *v = b & PACKY ? ONLY_LOADS : rg[t].home != instn ? "this word has an effect, and can't tell whether a pile outside it is still open. Pass in both the ref and its pile"
            : b & FOREIGN ? "this word doesn't take the pile that the ref points into, so it can only load from it" : b & SHUT ? FINISHED : NULL; if (v) err("store: expected %s, got a ref that only loads.\n   %s", str_of(need[0]), v); mark_pile(t, CHANGED|STORED, w); }
        if (p == P_EXIT) { cur = var(); dead = 1; } } } }

/* whether a field starts at the node i of a record. A name right before a word that takes one belongs to the value */
static int is_field(Nodes *l, int i) { return l->v[i].k == N_SYM && !(i+1 < l->n && l->v[i+1].k == N_WORD && among(syms[l->v[i+1].sym], " let at edit set with tag ")); }
static int walked; /* words, in this pass */
static void walk_node(Node *n) { int by = who; who = n->k == N_WORD ? n->sym : 0; if (!n->prelude) user_at = n->at; int s0 = cur; IR *r; if (++walked > WORDS_MAX) too_long(WORDS_MAX, "words");
    switch (n->k) {
    case N_INT: case N_FLT: push(n->k == N_INT ? tint : tflt); emit(I_CONST, s0)->i = n->i; break;
    case N_SYM: push(tsym); ty[cur].sym = n->sym + 1; emit(I_CONST, s0)->i = n->sym; break;
    case N_STR: push(list(tbyte)); r = emit(I_STR, s0); r->i = n->i; r->w = n->w; break;
    case N_BODY: push(!elab && n->y.n ? inst(claim(&n->y, &n->x, 0)) : body_of(&n->x)); break;
    case N_LIST: case N_REC: { Nodes *outer = brackets; brackets = &n->x; int c = cur, m = 0, d0 = dead, e = var_f(NOOWN|NOFN), in = nscope, t, at = 0, *lab = NULL; Val *e0 = env; if (!elab) cur = snil; IR *many = NULL; if (elab && n->k == N_LIST) { push(tint); many = emit(I_CONST, s0); } int base = cur; /* the slots start with how many there are */
#define ABOVE(s) for (int q = find(cur); q != base && ty[q].k == S_EXT; q = find(ty[q].a)) s
        if (n->k == N_LIST) { FOR(i, n->x.n) walk_node(&n->x.v[i]); ABOVE({ want(ty[q].b, e, "an element"); m++; }); if (many) many->i = m; t = seq(e, slots(m)); }
        else { int row = rnil; lab = calloc(n->x.n + 1, sizeof *lab); for (int i = 0; i < n->x.n; m++) { if (m == 256) err("a record of more than 256 fields"); if (n->x.v[i].k != N_SYM) err("a record is {'name value ...}"); int s = n->x.v[i++].sym, k; FOR(q, m) if (lab[q] == s) err("'%s is in this record twice", syms[s]); lab[m] = s;
                do { if (i >= n->x.n) err("'%s has no value in this record", syms[s]); walk_node(&n->x.v[i++]); k = 0; ABOVE(k++); } while (k <= m ? 1 : i < n->x.n && !is_field(&n->x, i)); if (k != m + 1) err("'%s has %d values in this record; it takes one", syms[s], k - m); }
            at = m; ABOVE(row = rext(lab[--at], ty[q].b, row)); t = mk(T_REC, row, 0); }
        if (dead && !d0) err("a literal can't hold code that fails"); int top = cur; if (!elab) leave(in); env = e0; cur = c; push(t); r = emit(n->k == N_LIST ? I_LIST : I_REC, s0); r->a = top; r->b = m; r->cs = lab; brackets = outer; break; }
    case N_SLOTS: push(seq(var_f(NOOWN|NOFN), slots(n->i))); emit(I_SLOTS, s0); break;
    case N_DEF: { if (elab) { Val *v = n->b->sig && n->b->sig != &n->y ? val_of(n->b) : val(n->b); if (n->b->sig) v->env = env; if (n->b->sig || (n->outer && !n->prelude)) { GROW(defs, ndefs, cdefs); defs[ndefs++] = v; } v->body = &n->x; break; }
        Bind *b = *now(n->sym); if (b && b->sig && !b->body) { if (b->in != brackets) err("'%s has its effect outside of these brackets, so its body goes there too", syms[n->sym]); claim(b->sig, &n->x, n->sym); b->body = &n->x; n->b = b; break; }
        int f; if (n->y.n) f = claim(&n->y, &n->x, n->sym); else { lvl++; f = infer(&n->x); lvl--; gen(f); } b = n->b = define(n->sym); b->body = &n->x; b->t = f; if (n->y.n && n->outer && !n->prelude) frame(b, &n->y); if (!show_ || n->prelude || file_at(n->at)) break;
        nshown = 0; hide_rest = rest_of(ty[f].a) == rest_of(ty[f].b); char i[4096] = "", o[4096] = ""; int left = rest_of(ty[f].b); showstack(i, ty[f].a); int seen_ = 0; FOR(k, nshown) seen_ |= shown[k] == left; /* not even a body from outside says what is left */
        if (rest_of(ty[f].a) != left && ty[left].lvl == GEN && !seen_) { printf("'%s never comes back, so it has no effect\n", syms[n->sym]); hide_rest = 0; break; } hide_rest = rest_of(ty[f].a) == left; showstack(o, ty[f].b); hide_rest = 0; printf("%s %s (...) effect '%s let\n", i, o, syms[n->sym]); break; }
    case N_TYPE: { if (elab) break; const char *w = syms[n->sym]; if (among(w, " int bool float sym byte str list pile stack pack packed slots ref either socket listener ")) err("'%s is already a type", w);
        Bind *b = define(n->sym); b->type = &n->x; if (!n->x.n) err("'%s stands for no type", w); Node use = *n; use.b = b; says_.n = says_.nk = 0; claiming = 1; tnamed(&use); claiming = 0; break; } /* read once here, so that its names are those of this place */
    case N_SIG: { if (elab) { val(n->b); break; } Bind *b = n->b = define(n->sym); b->sig = &n->y; b->in = brackets; b->t = tsig(&n->y, n->sym); break; }
    case N_IMPORT: { int k = n->i; if (!is(cur, S_NIL)) err("import needs an empty stack, and it holds %s", str_of(cur));
        if (!files[k].walked[elab]) { int from = nscope, mine = nfile; Nodes *outer = brackets, l = files[k].nodes; brackets = &files[k].nodes; if (!elab) for (int i = mine; i < from; i++) *now(scope[i].b->sym) = NULL; /* it sees none of the names here */ nfile = from; FOR(i, l.n) walk_node(&l.v[i]); brackets = outer; user_at = n->at;
            if (dead) err("%s ends in code that fails", shown_path(k)); if (!is(cur, S_NIL)) err("%s leaves %s on the stack. A file that is imported only defines", shown_path(k), str_of(cur)); files[k].walked[elab] = 1;
            if (!elab) { bodies(from); Bind **own = more(NULL, sizeof *own * (nscope - from + 1)); int j = 0; for (int i = from; i < nscope; i++) if (scope[i].own) own[j++] = scope[i].b; files[k].own = own; files[k].nown = j; leave(from); for (int i = mine; i < from; i++) *now(scope[i].b->sym) = scope[i].b; } nfile = mine; }
        if (!elab) FOR(i, files[k].nown) bring(files[k].own[i]); break; }
    case N_PLATFORM: { if (elab) break; int p = 1; const char *w = syms[n->sym]; while (platforms[p][0] && strcmp(platforms[p][0], w)) p++;
        if (!platforms[p][0]) { char all[200] = ""; for (int i = 1; platforms[i][0]; i++) { strcat(all, i > 1 ? ", '" : "'"); strcat(all, platforms[i][0]); } err("there is no platform '%s. They are %s", w, all); }
        if (!windows && !strcmp(w, "window")) err(shell_ ? "'window needs a window, and the shell has none. Put the program in a file" : "'window needs a window, and this is the terminal build. Build it with -DSLAP_SDL, or pass --headless to run without one");
#ifdef __EMSCRIPTEN__
        if (!strcmp(w, "net") || !strcmp(w, "process")) err("'%s is not in the wasm build: a browser has no TCP sockets, and no programs to run", w);
#endif
        files[file_at(n->at)].given |= 1u << p; FOR(i, nworld) if (platform_of(syms[world[i]->sym]) == p) bring(world[i]); break; }
    case N_CASE: { int v = pop("case"), c = cur, m = n->x.n / 2, any = sym("_"), rest = n->x.v[2*m-2].sym == any, row = rest ? var_f(NOOWN) : rnil, res = -1, d0 = dead, alld = 1; int *pt = calloc(m, sizeof(int));
        for (int i = m; i--; ) { int y = n->x.v[2*i].sym; if (y == any) { if (i != m-1) err("'_ must be case's last clause"); continue; } FOR(j, i) if (n->x.v[2*j].sym == y) err("case has two '%s clauses", syms[y]); row = rext(y, pt[i] = var(), row); }
        want(v, mk(T_TAG, row, 0), "case"); r = emit(I_CASE, s0); r->a = c; r->t = v; r->ncl = m; IRs *cl = r->cl = calloc(m, sizeof(IRs)); int *cs = r->cs = calloc(m * 2, sizeof(int)); U u0 = used, ur = used;
        FOR(i, m) { int y = n->x.v[2*i].sym; cur = c; dead = d0; used = u0; cs[2*i] = y; if (y != any) push(pt[i]); cs[2*i+1] = cur; run(body_of(&n->x.v[2*i+1].x), &cl[i], "case"); int d = dead; if (!d) ur = used;
            if (res >= 0) clash("case: the clauses before '%s leave %s, and it leaves %s%s", res, cur, syms[y]); if (res < 0 || (alld && !d)) res = cur; else if (!d) res = renew(res, cur, r->from); alld &= d; }
        dead = alld; used = ur; cur = find(res); r->s1 = cur; break; }
    case N_WORD: { const char *w = syms[n->sym]; Bind *b = n->b; if (!b || b->type) { b = *now(n->sym);
            if (!b) FOR(i, nworld) if (world[i]->sym == n->sym) err("'%s' is not defined here. It is a word of '%s: say '%s platform first", w, platforms[platform_of(w)][0], platforms[platform_of(w)][0]);
            if (!b) for (int i = 1; i < nfiles; i++) FOR(j, files[i].nown) if (files[i].own[j]->sym == n->sym) err("'%s' is not defined here. %s defines it, and a file sees only what it imports itself", w, shown_path(i));
            if (!b) { const char *lib = library_of(n->sym); if (lib) err("'%s' is not defined. %s defines it: import that file first", w, lib); err("'%s' is not defined. A word that calls itself says what it takes and gives: '%s [takes] [gives] (body) effect def", w, w); }
            if (b->type) err("'%s' is a type, not a word", w); }
        if (b->prim) { n->b = b; prim(b->prim, n); break; } n->b = b; Val *v = elab ? val_of(b) : NULL;
        if (!elab) { if (!b->body && !b->sig) { push(b->t); ty[cur].sym = b->known; break; } }
        else if (!v->body && !b->sig) { if (v->inst != instn) { if (v->inst) err("'%s is a name of the word around '%s. A word with an effect runs in its own frame, so pass it in", w, syms[planning->b->sym]); if (v->stamp > planning->stamp) err("'%s must have its value before '%s's effect, since '%s can be called from there on", w, syms[planning->b->sym], syms[planning->b->sym]); }
            push(v->t); ty[cur].sym = v->known; v->reads++; emit(I_NAME, s0)->v = v; break; }
        else if (b->sig && !v->body && !instn) err("'%s is called before its body", w);
        int nin = 0, nout = 0, whole = !b->sig; if (b->sig) { for (int q = find(ty[b->t].a), k = find(s0); ty[q].k == S_EXT; q = find(ty[q].a), nin++) if (ty[k].k == S_EXT) { whole |= holds(ty[k].b, 8) || (b->twice && doubled(ty[q].b, ty[k].b)); k = find(ty[k].a); } for (int q = find(ty[b->t].b); ty[q].k == S_EXT; q = find(ty[q].a)) nout++; }
        if (elab && whole) { v->reads++; r = emit(I_SCOPE, s0); plan(v->body, v->env, &r->x); r->s1 = cur; break; }
        int f = inst(b->t);
        clash("%s: it takes %s, but the stack is %s%s", ty[f].a, s0, w); cur = find(ty[f].b); if (!b->sig || !elab) break;
        r = emit(I_CALL, ty[f].a); r->v = v; r->n = nin; r->b = nout; while (used >> r->i) r->i++; break; } }
    who = by; }
static void walk(Nodes *l) { int at = user_at, in = nscope; Val *e = env; Nodes *outer = brackets; brackets = l; FOR(i, l->n) walk_node(&l->v[i]);
    if (!elab) { bodies(in); leave(in); } env = e; user_at = at; brackets = outer; }

/* ---- layout ----
   A record lies, and prints, with its fields sorted by name. A tagged value is its tag, then room for its largest payload. */
static int size(int t);
static int fields(int row, Field *f) { int n = 0; for (int r = find(row); ty[r].k == R_EXT; r = find(ty[r].b)) { if (n == 256) err("a record of more than 256 fields"); int i = n++; while (i && strcmp(syms[f[i-1].s], syms[ty[r].sym]) > 0) { f[i] = f[i-1]; i--; } f[i].s = ty[r].sym; f[i].t = ty[r].a; }
    if (copying != FREEZE) for (int i = 0, o = 0; i < n; i++) { f[i].o = o; o += size(f[i].t); } return n; }
static int parts(int t, Field *f) { return fields(ty[fields_of(t)].a, f); } /* of a record or an either */
static int field(Field *f, int n, int s) { int i = 0; while (i < n && f[i].s != s) i++; return i; }
#define LOC (1 << 24) /* a place from here on is a name's, not the stack's */
static int fits(I z) { if (z > 1 << 20) err("a value here takes %lld words, and the most is 1048576. Slots lie inside the value: use a pile, or list", z); return (int)z; }
static int cap(int l) { int n = ty[find(ty[find(l)].b)].sym; return kinds(l) == SLOTS && n > 0 ? n : 0; } /* how many slots it is, and 0 when nothing says it */
static int packs(int t) { return kinds(t) & (PACK|PACKED) && !(kinds(t) & ~(PACK|PACKED)); }
static int size(int t) { t = find(t); if (ty[t].sz >= 0) return ty[t].sz; Ty x = ty[t]; I z = 0;
    switch (x.k) { case T_INT: case T_BOOL: case T_FLT: case T_SYM: case T_BYTE: case T_SOCK: case T_REF: z = 1; break; case T_SEQ: z = kinds(t) == SLOTS ? 1 + (I)cap(t) * size(x.a) : packs(t) ? 3 : 2; break; case T_OWN: z = size(ty[x.lvl].ex); break;
    case T_REC: case T_TAG: { for (int r = find(x.a); ty[r].k == R_EXT; r = find(ty[r].b)) { int q = size(ty[r].a); if (x.k == T_REC) z = fits(z + q); else if (q > z) z = q; } if (x.k == T_TAG && !lone(t)) z++; break; } default: break; } return ty[t].sz = fits(z); }
static int end(int s) { s = find(s); if (ty[s].k != S_EXT) return 0; if (ty[s].sz < 0) { int e = end(ty[s].a) + size(ty[s].b); if (e >= LOC) err("the stack here is deeper than %d words", LOC); ty[s].sz = e; } return ty[s].sz; }
static int elem(int t) { return ty[find(t)].a; }
static int stride(int t) { return is(t, T_BYTE) ? 1 : 8 * size(t); } /* how many bytes an element takes: a list of bytes is packed */

/* A pack is its address, how many elements it has, and its end. Each element is written by the layout of its type: a byte or a bool in
   one byte, a tag as one byte, which of its type's tags it is, the payload of that tag alone, the slots that are filled, and the rest as words.
   A ref to an element before it in the same pack is how far back that lies, seven bits a byte and the low ones first. Any other is a zero and its address.
   A layout is ints: what comes, its place in the value, and how much. Nothing in a pack is aligned.
   NOTE: The tag's byte needs a table in each layout to turn it into the symbol that case looks for. Alternative: the symbol itself, and words
   throughout. A push is then one block copy, and a tag without a payload takes eight bytes and not one.
   NOTE: The distance takes as many bytes as it needs. Alternative: two or four bytes, as the type says, in Goose's way. Each such type then says how large its pack may grow, and a push past that stops the program.
   NOTE: A ref says by itself which of the two it is. Alternative: the type. Once two packs are finished, their refs have one type. */
enum { K_END, K_WORDS, K_BYTES, K_REF, K_TAG, K_SLOTS };
static int *layouts, nlayouts, clayouts, joint; /* joint: the last step, if what comes next may lengthen it, or -1 */
static void lay(int v) { GROW(layouts, nlayouts, clayouts); layouts[nlayouts++] = v; }
static void lay_type(int t, int at) { step(); t = fields_of(t); int k = ty[t].k, slots_ = kinds(t) == SLOTS, me = nlayouts; Field f[256];
    if (k == T_REC) { int n = parts(t, f); FOR(i, n) lay_type(f[i].t, at + f[i].o); }
    else if (k == T_TAG) { int n = parts(t, f); if (lone(t)) { lay_type(f[0].t, at); return; } lay(K_TAG); lay(at); lay(n); lay(0); FOR(i, n) { lay(f[i].s); lay(0); } FOR(i, n) { layouts[me+5+2*i] = nlayouts; joint = -1; lay_type(f[i].t, at + 1); lay(K_END); } layouts[me+3] = nlayouts; joint = -1; }
    else if (slots_) { lay(K_SLOTS); lay(at); lay(size(elem(t))); lay(0); joint = -1; lay_type(elem(t), 0); lay(K_END); layouts[me+3] = nlayouts; joint = -1; }
    else if (size(t)) { int step_ = k == T_BYTE || k == T_BOOL ? K_BYTES : k == T_REF ? K_REF : K_WORDS, n = size(t); if (joint >= 0 && layouts[joint] == step_ && layouts[joint+1] + layouts[joint+2] == at) layouts[joint+2] += n; else { joint = me; lay(step_); lay(at); lay(n); } } }
static int layout_of(int t) { int from = nlayouts; joint = -1; lay_type(t, 0); lay(K_END); return from; }

/* ---- instances: one per word with an effect and the types it runs at ----
   in and out are the stacks that it takes and gives, with a number below 0 for each region. */
typedef struct { Val *v; int in, out, bits[64], regions[64], nregions, s0, s1, start, frame, stacks, win, wout, callers, weight, large, rings, for_ring, inside, next; U frees; IRs ir, calls; } Fn; static Fn **fns; static int nfns;
/* Says in found, for each region of a frozen type, which kind of open pile it is of, and NAMED when the type has it at all */
enum { NAMED = 64 }; static int found[64]; static void find_regions(int t) { step(); t = find(t); Ty x = ty[t]; if (!t || x.shut) return; if (x.r < 0) found[-x.r-1] |= NAMED | (x.k == T_KIND ? x.flags & OWNED : 0); find_regions(x.a); find_regions(x.b); }
static int top_of(int s, int n) { s = find(s); return n && ty[s].k == S_EXT ? mk(S_EXT, top_of(ty[s].a, n - 1), ty[s].b) : snil; }
/* The word v at the types in and out. What its regions stand for at the call is in frozen, and when says when that was: a pile that was finished since was open then */
static Fn fn_of(Val *v, int in, int out_, int when) { Fn g = { .v = v, .in = in, .out = out_, .nregions = nfrozen }; memset(found, 0, sizeof found); find_regions(in); FOR(k, nfrozen) { int own = found[k] & OWNED, b = frozen[k] ? rg[frozen[k]].bits : own == PACK ? PACKY : 0, taken = found[k] & NAMED, open = frozen[k] && (b & (OPEN|FOREIGN|HELD) || rg[frozen[k]].shut > when);
        /* Where a ref that the word gives points when nothing says it: into a list, or when the caller stores through it, into a pile that no one has, so the word can't give a ref into a list there */
        g.bits[k] = (b & PACKY) | (own ? OPEN : taken ? frozen[k] && seen(frozen[k]) & SHUT && !open ? SHUT : FOREIGN : b & STORED ? FOREIGN|STORED : SHUT); if (!own && !taken && frozen[k] && !mark_bits(frozen[k], open ? MIXED : g.bits[k] == SHUT ? SHUT : 0)) err("%s: %s", syms[v->b->sym], viol); } return g; }
static int add_fn(Fn g) { static int c; if (nfns == FNS_MAX) too_long(FNS_MAX, "words with an effect, each counted once for each set of types it runs at"); g.next = g.v->fns; g.v->fns = nfns; GROW(fns, nfns, c); fns[nfns] = more(NULL, sizeof g); *fns[nfns] = g; return nfns++; }
static int instance(IR *r) { nfrozen = 0; user_at = r->at; int in = copy_as(FREEZE, top_of(r->s0, r->n)), out_ = copy_as(FREEZE, top_of(r->s1, r->b)); r->cs = memcpy(more(NULL, sizeof frozen), frozen, sizeof frozen); r->a = nfrozen; Fn g = fn_of(r->v, in, out_, r->when);
    for (int k = r->v->fns; k; k = fns[k]->next) { Fn *f = fns[k]; if (f->nregions == g.nregions && !memcmp(f->bits, g.bits, sizeof g.bits) && same(g.in, f->in) && same(g.out, f->out)) return k; }
    return add_fn(g); }
/* Plans the body of a word with an effect at its own types */
static void plan_fn(Fn *f) { int before = since; planning = f->v; used = 0; dead = 0; out = &f->ir; user_at = f->v->b->at; memset(rmap, 0, sizeof rmap); FOR(k, f->nregions) rmap[k] = f->regions[k] = region(f->bits[k]);
    int t = f->in ? copy_as(INST, mk(T_FN, f->in, f->out)) : mk(T_FN, copy_as(LEARNED, ty[f->v->b->t].a), 0); cur = f->s0 = ty[t].a; f->s1 = ty[t].b; settled = nty; since = nrg; Val *e = env; env = f->v->env; nest++; walk(f->v->body); nest--; env = e; const char *w = syms[f->v->b->sym]; if (f->in) { still_open(0, w); want(cur, f->s1, w); } settled = 0; since = before; }
static int gives(int p) { return p < I_CONST && word_types[p] && is(ty[word_types[p]].b, S_EXT); }
static int is_sys(int p) { return (p >= P_SHOW && p <= P_SEND) || p == P_CLOSE; }
static int makes(IR *r) { return r->p == P_FAIL ? !is_text(cell(r->s0, 0)) : r->p == P_STRFLT || (is_sys(r->p) && gives(r->p) && holds(cell(r->s1, 0), 1)); } /* whether a word of the run time writes on a stack */
/* Settles what the walk left open in code: which instance each call runs, and how many stacks f needs. A number whose type nothing says, as in a loop over an empty list, is an int */
static void settle_ir(IRs *l, Fn *f) { FOR(i, l->n) { IR *r = l->v[i]; int p = r->p; if ((p >= P_BELOW && p <= P_BITSF) || p == P_EQ) FOR(k, r->n) { int t = find(cell(r->s0, k)); if (ty[t].k == T_SEQ) t = find(elem(t)); if (ty[t].k == T_VAR && ty[t].flags & (NUM|LANED)) ty[t].to = tint; }
        if (p == I_CALL) { if (!r->v->body && live) continue; /* its body comes in a later line of the shell */ if (!r->v->body) { user_at = r->at; err("'%s has an effect but no body", syms[r->v->b->sym]); } r->t = instance(r); GROW(f->calls.v, f->calls.n, f->calls.c); f->calls.v[f->calls.n++] = r; } else if (((p >= P_PILE && p <= P_PACK) || makes(r)) && r->a >= f->stacks) f->stacks = r->a + 1;
        settle_ir(&r->x, f); settle_ir(&r->y, f); FOR(k, r->ncl) settle_ir(&r->cl[k], f); } }
#define CALLS(r, f) for (IR **c_ = (f)->calls.v, *r; c_ < (f)->calls.v + (f)->calls.n && (r = *c_); c_++)
/* What each word does to each pile: its own code first, then what the words it calls do to the piles they take. It is known only after the walk, since a loop's end can tell which pile a ref in it points into. */
static void carry(void) { do { carried = 0; FOR(i, nfns) { instn = i; CALLS(r, fns[i]) { user_at = r->at; FOR(k, r->a) mark_pile(r->cs[k], rg[rfind(fns[r->t]->regions[k])].bits & (VIEWED|CHANGED|MIXED|STORED), syms[r->v->b->sym]); } } } while (carried); instn = 0; }
/* The word i needs more stacks than there are: some word leads back to itself with a pile open, or a call lies too deep. Words
   that lead to each other are in one ring, which Tarjan's algorithm finds in one walk over the calls */
static int *met, *ring, *path, npath, nmet; static int visit(int f) { int l = met[f] = ++nmet, at = npath; path[npath++] = f; CALLS(r, fns[f]) if (!ring[r->t]) { int m = met[r->t] ? met[r->t] : visit(r->t); if (m < l) l = m; } if (l == met[f]) while (npath > at) ring[path[--npath]] = f + 1; return l; }
static void rings(void) { size_t z = sizeof(int) * nfns; met = memset(more(met, z), 0, z); ring = memset(more(ring, z), 0, z); path = more(path, z); nmet = npath = 0; FOR(k, nfns) if (!met[k]) visit(k); }
static void too_deep(Fn *f) { rings();
    FOR(k, nfns) CALLS(r, fns[k]) if (r->i > 0 && ring[r->t] == ring[k]) { user_at = r->at; err("'%s %s, so each call would need another stack. Pass the pile to it instead", syms[r->v->b->sym], r->t == k ? "calls itself while a pile is open here" : "leads back here while a pile is open"); }
    CALLS(r, f) if (r->i > 0 && r->i + fns[r->t]->stacks > LANES) { user_at = r->at; err("'%s takes %d stacks and %lld are in use here, of the %d that there are. Each open pile takes one", syms[r->v->b->sym], fns[r->t]->stacks, r->i, LANES); } }
static void count_stacks(void) { for (int ch = 1; ch; ) { ch = 0; FOR(i, nfns) CALLS(r, fns[i]) { int m = r->i + fns[r->t]->stacks; if (m > fns[i]->stacks) { fns[i]->stacks = m; ch = 1; if (m > LANES) too_deep(fns[i]); } } } }

/* A short word, and one with a single call, is written at its call, and has no code of its own. A word that leads back to itself always has its own.
   What is written inside of such a word takes room at each depth of the calls, so there it is a short word of small values alone.
   NOTE: This changes no meaning, since the plan is the same one. Alternative: each call is a call. Programs then run up to a fifth slower. */
enum { SHORT = 16, SMALL = 8 };
static int weigh_ir(IRs *l, int *large); static int weigh(Fn *f) { if (!f->weight) { f->weight = 1; if (!shell_ && !f->rings) { int large = 0; f->weight += weigh_ir(&f->ir, &large); f->inside = f->for_ring ? f->weight <= SHORT && large <= SMALL : f->weight <= SHORT || f->callers == 1; f->large = large; } } return f->inside ? f->weight : 1; }
static int weigh_ir(IRs *l, int *large) { int w = l->n; FOR(i, l->n) { IR *r = l->v[i]; if (r->p == I_CALL) { Fn *f = fns[r->t]; w += weigh(f); if (f->inside && f->large > *large) *large = f->large; } if (is(r->s1, S_EXT)) { int z = size(cell(r->s1, 0)); if (z > *large) *large = z; } w += weigh_ir(&r->x, large) + weigh_ir(&r->y, large); FOR(k, r->ncl) w += weigh_ir(&r->cl[k], large); } return w; }

/* ---- what stays ----
   A word, a turn of a loop and a build give back what they made at their end, unless a value that they leave can lead there, or they store a list
   or a ref into a pile from outside. left gives the type of such a value on the stack s, of what is newer than from, or -1. */
static int left(int s, int from) { for (s = find(s); s >= from && ty[s].k == S_EXT; s = find(ty[s].a)) if (holds(ty[s].b, 1)) return ty[s].b; return -1; }
static int turn_keeps(IR *r) { return left(r->p == P_WHILE ? r->t : r->p == I_SCOPE ? r->s1 : r->b, r->from); }
static int exit_keeps(IR *r) { return r->p == P_WHILE && left(r->b, r->from) >= 0; } /* What a while hands back is the stack after its last test, which can hold a list its turns do not. */
static U own_lanes(int t) { t = find(t); Ty x = ty[t]; return !t || x.k == T_OWN ? 0 : x.k == T_KIND ? x.flags & OWNED && x.r ? (U)1 << lane_of_region(x.r) : 0 : own_lanes(x.a) | own_lanes(x.b); }
static void facts(IR *r);
/* The stacks that code leaves more on. Code that always ends in fail needs no release, as in the reason of a stop */
static U raised(IRs *l, int *low, int *stop) { U m = 0; int s = 0; FOR(i, l->n) { IR *r = l->v[i]; facts(r); m |= r->up; s |= r->stop; if (r->low < *low) *low = r->low; } *stop = s; return s ? 0 : m; }
static void facts(IR *r) { if (r->done) return; r->done = 1; r->low = INT_MAX; int s, p = r->p; r->inner = raised(&r->x, &r->low, &s); r->stop = p == P_FAIL || p == P_EXIT || ((p == I_SCOPE || p == P_DIP || p == P_BUILD) && s); r->inner |= raised(&r->y, &r->low, &s); FOR(k, r->ncl) r->inner |= raised(&r->cl[k], &r->low, &s);
    if (p == P_STORE && holds(cell(r->s0, 1), 1)) r->low = rfind(ty[find(cell(r->s0, 0))].r);
    if (p == I_SCOPE || p == P_EACH || p == P_WHILE || p == P_BUILD) { int keep = r->low < r->regions; r->frees = keep || turn_keeps(r) >= 0 ? 0 : r->inner; r->up = keep || turn_keeps(r) >= 0 || exit_keeps(r) ? r->inner : 0; if (p == P_BUILD) r->up |= own_lanes(r->t); } /* A build raises its own piles' stacks when it ends. */
    else r->up = p == I_CALL ? fns[r->t]->frees ? 0 : (((U)1 << fns[r->t]->stacks) - 1) << r->i : (p >= P_PILE && p <= P_PACK) || makes(r) ? (U)1 << r->a : r->inner; }

/* ---- code ----
   Every operand is a place in the running word's frame: the stack first, then its names. An op's first operand is where its result goes. */
#define FORMS(n, X) X(n##B) X(n##1) X(n##N) X(n##F) /* of elements that are bytes, a word, or more words, and of those of slots */
#define COMPARE(n, X) X(n) X(n##K) X(J##n) X(J##n##K) /* K: the right side is a constant. J: jump unless */
#define OPS(X) X(MOVI) X(MOV1) X(MOV2) X(MOVN) X(MOVG) X(SWAP1) X(SWAPN) X(STR) X(ADD) X(ADDK) X(SUB) X(SUBK) X(MUL) X(MULK) X(DIV) X(DIVK) X(MOD) X(MODK) X(BAND) X(BANDK) X(BOR) X(BORK) X(BXOR) X(BXORK) X(SHL) X(SHLK) X(SHR) X(SHRK) \
    COMPARE(LT, X) COMPARE(GE, X) COMPARE(EQ, X) COMPARE(NE, X) X(FADD) X(FSUB) X(FMUL) X(FDIV) X(FLT) X(FGE) X(ATAN2) X(NEG) X(ITOF) X(FTOI) X(SQRT) X(EXP) X(LOG) X(ITOB) X(EQM) X(EQT) X(JMP) X(JZ) X(JNZ) X(JNTAG) X(SWITCH) \
    X(ADR) FORMS(EACH, X) FORMS(LOAD, X) FORMS(STORE, X) FORMS(PUSH, X) FORMS(ALL, X) FORMS(POP, X) FORMS(GET, X) FORMS(PUT, X) FORMS(REF, X) X(EACHP) X(LOADP) X(PUSHP) X(NEXT) X(PILE) X(TOP) X(POUR) X(SLICE) \
    X(LADD) X(LSUB) X(LMUL) X(LLT) X(LFADD) X(LFSUB) X(LFMUL) X(LFLT) X(PICK) X(SYS) X(FAIL) X(MARK) X(REWIND) X(CALL) X(RET) X(HALT)
#define X(n) O_##n,
enum { OPS(X) };
#undef X
/* for --profile: the words around each int of the code, as a place in within. 0 is the top of a word with its own frame */
static struct { int up, sym; } *within; static int nwithin = 1, cwithin, inside, *insides, profile;
static int *places, *code, ncode, ccode, *patch, npatch, cpatch, lastop, nloc, mx, cfn, shift, lift, stuck; /* stuck: the code from here on never runs. lift: how many stacks lie below those of a word that is written at its call. shift: an edit's body that leaves the stack under the record alone runs above the record, which stays in place */
static struct { char *w; I n; } *strs; static int nstrs, cstrs;
static void raw(int v) { int c = ccode; GROW(code, ncode, ccode); if (c != ccode) { places = more(places, sizeof(int) * ccode); insides = more(insides, sizeof(int) * ccode); } places[ncode] = user_at; insides[ncode] = inside; code[ncode++] = v; }
static void sl(int v) { if (v >= LOC) { GROW(patch, npatch, cpatch); patch[npatch++] = ncode; } raw(v); }
static int local(int n) { int l = LOC + nloc; nloc += n; if (nloc > 1 << 28) err("the names here take more than %d words", 1 << 28); return l; }
static void room(int n) { if (n >= LOC) err("the stack here is deeper than %d words", LOC); if (n > mx) mx = n; }
/* What lies on the stack but was not copied there yet: the n words at src, or the constant k. An op reads it from where it is. An op that writes on src copies it first.
   own: nothing else has it, so it may change where it is. last: the value that the last op to touch the stack made, which can still go to another place.
   NOTE: Alternative: each value goes to its place, and the copies that nothing needed are undone. Each op then needs a rule of its own for what it may undo. */
enum { KONST = -1 }; typedef struct { int pos, n, src, own; I k; } Later; static Later lz[64]; static int nlz; static struct { int at, d, n; } last;
static void put_at(int d, Later e), copy_to(int d, int s, int n);
static int over(Later e, int d, int n) { return e.src != KONST && e.src < d + n && e.src + e.n > d; }
static void park(Later *e) { int st = local(e->n); copy_to(st, e->src, e->n); e->src = st; e->own = 0; } /* a place among the names never changes, so a name may be any part of one */
static void take_out(int i) { Later e = lz[i]; memmove(lz + i, lz + i + 1, sizeof *lz * (--nlz - i)); put_at(e.pos, e); }
static void flush_to(int pos) { while (nlz && lz[0].pos < pos) take_out(0); } /* what lies under pos. What a later op still reads stays in lz, so that no copy lands on it */
static void flush(void) { flush_to(INT_MAX); }
/* What is in the way waits among the names, and not at its own place: an op that is being written may read that one */
static void writes_on(int d, int n) { FOR(i, nlz) if (over(lz[i], d, n)) park(&lz[i]); }
static void opx(int o) { last.n = 0; lastop = ncode; raw(o); }
static void op(int o, int d, int n) { writes_on(d, n); opx(o); sl(d); last.at = lastop; last.d = d; last.n = n; }
static void copy_to(int d, int s, int n) { if (d == s || !n) return; op(n == 1 ? O_MOV1 : n == 2 ? O_MOV2 : O_MOVN, d, n); sl(s); if (n > 2) raw(n); }
/* The same when nothing reads s again. What may read it is in lz, or is a name or a constant: whoever holds other values aside copies them */
static void move_to(int d, int s, int n) { int ok = d != s && n && s < LOC && last.n == n && last.d == s && (n == 1 || d >= LOC || d < s); FOR(i, nlz) ok &= !over(lz[i], d, n) && !over(lz[i], s, n);
    if (!ok) { copy_to(d, s, n); return; } code[last.at + 1] = last.d = d; if (d >= LOC) { GROW(patch, npatch, cpatch); patch[npatch++] = last.at + 1; } }
static void put_at(int d, Later e) { if (e.src == KONST) { op(O_MOVI, d, 1); raw((int)(uint32_t)(U)e.k); raw((int)(e.k >> 32)); } else if (e.src == e.pos || e.own) move_to(d, e.src, e.n); else copy_to(d, e.src, e.n); }
static void later_(int pos, int n, int src, int own, I k) { if (!n || src == pos) return; if (nlz == 64) flush(); int i = nlz++; for (; i && lz[i-1].pos > pos; i--) lz[i] = lz[i-1]; lz[i] = (Later){ pos, n, src, own, k }; room(pos + n); }
static void again(Later e, int pos) { later_(pos, e.n, e.src, e.own, e.k); }
/* The value of n words at the place pos of the stack, which is the topmost that was not taken yet */
static Later take(int pos, int n) { return nlz && lz[nlz-1].pos == pos && n ? lz[--nlz] : (Later){ pos, n, pos, 1, 0 }; }
static int at(Later e) { if (e.src != KONST) return e.src; put_at(e.pos, e); return e.pos; }
static int take_at(int pos, int n) { return at(take(pos, n)); }
static int look(int pos, int n) { Later e = take(pos, n); int s = at(e); e.src = s; if (s != pos) again(e, pos); return s; } /* it stays */
static Later change(int pos, int t) { int n = size(t); Later e = take(pos, n); if (e.src >= LOC || e.src == KONST || (e.src != pos && !e.own && !(kinds(t) & OWNED))) { put_at(pos, e); e.src = pos; } return e; } /* its words change where they are, and then it goes back with again */
static void alone(Later *e) { if (e->src != KONST && e->src != e->pos && e->src < LOC) park(e); } /* no longer on a place that belongs to another value */
static int here(void) { last.n = 0; lastop = -1; return ncode; }
static void land(int p) { if (p) code[p] = here(); }
static int jump(int to) { opx(O_JMP); raw(to); here(); return ncode - 1; }
/* Jumps when the test t is sense; gives the place that holds where to. */
static int branch(int pos, int sense) { flush_to(pos); Later t = take(pos, 1); int o = last.n == 1 && last.at == lastop && t.src == t.pos && last.d == t.pos ? code[last.at] - O_LT : -1; if (o >= 0 && o < 16 && !(o & 2)) code[last.at] = O_LT + (sense ? o ^ 4 : o) + 2; else { int s = at(t); opx(sense ? O_JNZ : O_JZ); sl(s); } raw(0); here(); return ncode - 1; }
static void binary(int o, int d) { int cmp = o >= O_LT && o < O_LT + 16; if (cmp) flush_to(d); /* so that a branch on it can follow at once */ Later b = take(d + 1, 1); if (b.src == KONST && (b.k != (int)b.k || o >= O_FADD)) b.src = at(b); Later a = take(d, 1); int swaps = o == O_ADD || o == O_MUL || o == O_BAND || o == O_BOR || o == O_BXOR || o == O_EQ; if (swaps && a.src == KONST && b.src != KONST && a.k == (int)a.k && o < O_FADD) { Later t = a; a = b; b = t; }
    /* not of a comparison is the other one */
    if (o == O_EQ && b.src == KONST && !b.k && last.n == 1 && last.at == lastop && a.src == d && last.d == d && code[last.at] >= O_LT && code[last.at] < O_LT + 16) { code[last.at] = O_LT + ((code[last.at] - O_LT) ^ 4); return; }
    int k = b.src == KONST, y = k ? 0 : at(b), x = at(a); op(o + k, d, 1); sl(x); if (k) raw((int)b.k); else sl(y); }
static int mark(U m) { if (!m) return 0; int l = local(__builtin_popcountll(m)); lastop = ncode; raw(O_MARK); sl(l); raw(m << lift); return l; }
static void rewind_(U m, int l) { if (m) { lastop = ncode; raw(O_REWIND); sl(l); raw(m << lift); } }
static void tops(int t, int at_) { t = find(t); Field f[256]; if (ty[t].k == T_REC) { int n = parts(t, f); FOR(i, n) tops(f[i].t, at_ + f[i].o); } else if (ty[t].k == T_TAG && is(ty[t].a, R_EXT)) tops(elem(ty[t].a), at_ + !lone(t)); else if (ty[t].k == T_SEQ && kinds(t) & OWNED) { int p = packs(t); opx(O_TOP); raw(lane_of_region(ty[find(ty[t].b)].r) + lift); sl(at_ + 2*p); raw(p ? 0 : stride(elem(t))); } } /* a pack's end, and no elements past that */
static int form(int l) { int z = stride(elem(l)); return kinds(l) == SLOTS ? 3 : z == 1 ? 0 : z == 8 ? 1 : 2; }
static int width(int l) { return kinds(l) == SLOTS ? 8 * size(elem(l)) : stride(elem(l)); }
/* pushes the value at v on the container l right under it */
static void push_(int l, int v) { int t = elem(l), n = size(t), s = take_at(v, n), z = size(l); Later h = change(v - z, l); writes_on(h.src, z); opx(packs(l) ? O_PUSHP : O_PUSHB + form(l)); sl(s); sl(h.src); raw(packs(l) ? n : width(l)); raw(packs(l) ? layout_of(t) : cap(l)); again(h, v - z); }
static void write_(IRs *l);
static void body_(IRs *l) { write_(l); if (!stuck) flush(); }
static int E(int s) { return end(s) + shift; }
/* Makes a record of type t at the place to. Its field names[i] is now at v[i]. What lies on the stack waits among the names first, unless each field is in its place */
static void gather(int to, int t, int m, const int *names, Later *v) { Field f[256]; int n = parts(t, f), moved = 0; FOR(i, m) moved |= v[i].n && v[i].src != to + f[field(f, n, names[i])].o; if (!moved) return; FOR(i, m) if (v[i].n && v[i].src != KONST && v[i].src < LOC) park(&v[i]); /* a copy of each, since move_to knows only the readers that are in lz, and one field may read another's place */
    FOR(i, m) if (v[i].n) { v[i].own = 0; v[i].pos = -1; put_at(to + f[field(f, n, names[i])].o, v[i]); } }
/* The same for the record at q, of type t, with its field s at v, or a new one */
static void regather(int to, int t, int q, int t2, int s, Later v) { Field f[256]; int n = parts(t, f), names[257], k = 0; Later w[257]; FOR(i, n) if (f[i].s != s) { names[k] = f[i].s; w[k++] = (Later){ -1, size(f[i].t), q + f[i].o, 0, 0 }; } names[k] = s; w[k++] = v; gather(to, t2, k, names, w); }
static void record_(IR *r, int o) { int s = find(r->a); Later v[256]; for (int i = r->b; i--; s = find(ty[s].a)) { int z = size(ty[s].b); v[i] = take(E(s) - z, z); v[i].n = z; } gather(o, cell(r->s1, 0), r->b, r->cs, v); }
static void write_body(Fn *f) { int low, s; U m = f->frees ? raised(&f->ir, &low, &s) : 0; int k = mark(m); write_(&f->ir); if (!stuck) rewind_(m, k); }
static int twice; static void ir(IR *r, IR *nx, int *skip) { user_at = r->at; int p = r->p, o = E(r->s0), e = E(r->s1); room(o); room(e); Field f[256];
#define T(i) cell(r->s0, i) /* the type of an argument, from the top */
    switch (p) {
    case I_CONST: later_(o, 1, KONST, 1, r->i); break;
    case I_STR: GROW(strs, nstrs, cstrs); strs[nstrs].w = r->w; strs[nstrs].n = r->i; op(O_STR, o, 2); raw(nstrs++); break;
    case I_SLOTS: later_(o, 1, KONST, 1, 0); flush(); break;
    case I_LIST: flush(); break;
    case I_NAME: { Val *v = r->v; int n = size(v->t), s = v->slot; if (v->fixed) { later_(o, 1, KONST, 1, v->k); break; } if (!s && n) err("a name of a loop's first turn is read in a later one: a bug in slap"); if (v->inst || !cfn) { later_(o, n, s, 0, 0); break; } if (!n) break;
        if (nx && nx->p == P_AT) { int m = parts(v->t, f), i = field(f, m, nx->i); s += f[i].o; n = size(f[i].t); *skip = 1; if (!n) break; } op(O_MOVG, o, n); raw(s - LOC); raw(n); break; }
    case P_LET: { Val *v = r->v; v->fixed = 0; int n = size(v->t); Later q = take(e, n); int kept = shell_; /* a later line may read it, also from a body */ if ((!v->reads && !kept) || !n) break; if (q.src == KONST) { v->fixed = 1; v->k = q.k; break; } if (q.src >= LOC) { v->slot = q.src; break; }
        /* x is read twice at once, as in dup: it stays, and the second is a copy of it */
        if (twice && !kept) { later_(e, n, q.src, 0, 0); later_(e + n, n, q.src, 0, 0); *skip = 2; break; }
        v->slot = local(n); put_at(v->slot, q); break; }
    case P_SWAP: { int b = size(T(0)), a = size(T(1)), q = o - a - b; if (!a || !b) break; Later y = take(q + a, b), x = take(q, a); alone(&x); alone(&y); writes_on(q, a + b); int ry = y.src == q + a, rx = x.src == q;
        if (rx && ry) { if (a == 1 && b == 1) { opx(O_SWAP1); sl(q); sl(q+1); } else { opx(O_SWAPN); sl(q); raw(a); raw(b); } } else if (ry) { move_to(q, q + a, b); again(x, q + b); } else if (rx) { move_to(q + b, q, a); again(y, q); } else { again(y, q); again(x, q + b); } break; }
    case P_DIP: { int n = size(T(1)), c = o - n; Later q = take(c, n); if (n && q.src != KONST && q.src < LOC) { int st = local(n); put_at(st, q); q.src = st; q.own = 0; } write_(&r->x); if (!stuck) again(q, E(r->b)); break; }
    case P_NEG: if (is(T(0), T_FLT)) { int s = take_at(o-1, 1); op(O_NEG, o-1, 1); sl(s); } else { later_(o, 1, KONST, 1, -1); room(o + 1); binary(O_MUL, o-1); } break;
    case P_AND: case P_OR: binary(p == P_AND ? O_BAND : O_BOR, o-2); break;
    case P_ADD: case P_SUB: case P_MUL: case P_DIV: case P_MOD: case P_BAND: case P_BOR: case P_BXOR: case P_SHL: case P_SHR: case P_LT: case P_GE: case P_ATAN2: case P_BELOW: { int t = T(0), k = p == P_BELOW ? 3 : p - P_ADD;
        if (is(t, T_SEQ)) { int z = size(t), b = take_at(o - z, z), a = take_at(o - 2*z, z); op((is(elem(t), T_FLT) ? O_LFADD : O_LADD) + k, o - 2*z, z); sl(a); sl(b); break; }
        binary(is(t, T_FLT) ? (p == P_LT ? O_FLT : p == P_GE ? O_FGE : p == P_ATAN2 ? O_ATAN2 : O_FADD + k) : p == P_LT ? O_LT : p == P_GE ? O_GE : O_ADD + 2*k, o-2); break; }
    case P_ITOF: case P_FTOI: case P_SQRT: case P_EXP: case P_LOG: case P_ITOB: { int s = take_at(o-1, 1); op(O_ITOF + p - P_ITOF, o-1, 1); sl(s); break; }
    case P_BTOI: case P_FBITS: case P_BITSF: break; /* only the type changes */
    case P_PICK: { int t = T(0), z = size(t), n = size(elem(t)), m = o - 2*z - size(T(2)); if (n > 1) flush(); int b = take_at(o - z, z), a = take_at(o - 2*z, z), w = take_at(m, size(T(2))); op(O_PICK, m, z); sl(w); sl(a); sl(b); raw(n); break; }
    case P_EQ: { int t = find(T(0)), n = size(t), k = ty[t].k, plain = k == T_SEQ && kinds(t) != SLOTS && !packs(t) && (is(elem(t), T_BYTE) || is(elem(t), T_INT) || is(elem(t), T_BOOL) || is(elem(t), T_SYM)); if (k == T_INT || k == T_BOOL || k == T_SYM || k == T_BYTE) { binary(O_EQ, o-2); break; }
        if (!n) { later_(o, 1, KONST, 1, 1); break; } int b = take_at(o - n, n), a = take_at(o - 2*n, n); op(plain ? O_EQM : O_EQT, o - 2*n, 1); sl(a); sl(b); raw(plain ? stride(elem(t)) : t); break; }
    case P_IF: { int q = branch(E(r->a), 0), end_ = 0, s; body_(&r->x); s = stuck; stuck = 0; if (!s && r->y.n) end_ = jump(0); land(q); body_(&r->y); land(end_); here(); stuck &= s; break; }
    case P_WHILE: { facts(r); flush(); int k = mark(r->frees), q = jump(0), top = here(); body_(&r->y); stuck = 0; rewind_(r->frees, k); land(q); write_(&r->x); if (stuck) break; int back = branch(E(r->b), 1); code[back] = top; if (!exit_keeps(r)) rewind_(r->frees, k); here(); break; } /* the test sits below the body, so a turn costs one jump */
    case P_EACH: { facts(r); int q = r->i, n = size(r->t), c = E(r->a), z = size(q), slots_ = kinds(q) == SLOTS, pk = packs(q), st = local(2); Later h = take(c, z); IR *one = r->x.n == 1 ? r->x.v[0] : NULL; int into = one && one->p == P_PUSH ? cell(one->s0, 1) : 0;
        /* xs (push) each is one block copy: the pile lies right under the list */
        int all = into && !pk && !packs(into) && width(into) == width(q) && n; if (slots_) { int s = h.src; if (s == KONST || (s < LOC && !all)) { s = s == KONST ? c : local(z); put_at(s, h); } op(O_ADR, st, 2); sl(s); } else { h.n = 2; put_at(st, h); } last.n = 0;
        if (all) { int zi = size(into); Later d = change(c - zi, into); writes_on(d.src, zi); opx(O_ALLB + form(into)); sl(st); sl(d.src); raw(width(q)); raw(cap(into)); again(d, c - zi); break; }
        flush(); int k = mark(r->frees), j = jump(0), top = here(); room(c + n); body_(&r->x); stuck = 0; rewind_(r->frees, k); land(j); opx(pk ? O_EACHP : O_EACHB + (width(q) == 1 ? 0 : width(q) == 8 ? 1 : 2)); sl(c); sl(st); raw(pk ? layout_of(r->t) : width(q)); raw(top); here(); break; }
    case P_EDIT: { int z = size(r->t), c = o - z, t2 = cell(r->s1, 0), hit = field(f, parts(r->t, f), r->i), at_ = f[hit].o, fz = size(f[hit].t), gz, q = e - size(t2); hit = field(f, parts(t2, f), r->i); gz = size(f[hit].t); room(o + fz);
        int m = q - c; /* what it leaves under the record lies above it for now, and a swap that follows is done by that */
        if (!r->n && fz == gz) { Later v = take(c, z); if (v.src == KONST || !v.own) { put_at(c, v); v.src = c; } later_(o, fz, v.src + at_, 1, 0); shift += z; write_(&r->x); shift -= z; if (stuck) break; Later w = take(o + m, fz); if (w.src != v.src + at_) put_at(v.src + at_, w); FOR(i, nlz) lz[i].own &= !over(lz[i], v.src + at_, fz); /* the record has those words again */ again(v, c); if (m && z && nx && nx->p == P_SWAP && size(cell(r->s1, 1)) == m) *skip = 1; else if (m && z) { flush(); opx(O_SWAPN); sl(c); raw(z); raw(m); } break; }
        flush(); int st = local(z); copy_to(st, c, z); copy_to(c, c + at_, fz); body_(&r->x); if (stuck) break; room(q + gz + size(t2)); regather(q, r->t, st, t2, r->i, (Later){ q, gz, q, 1, 0 }); break; }
    case P_SET: { int z = size(T(1)), vz = size(T(0)), c = o - z - vz, hit = field(f, parts(T(1), f), r->i); if (size(f[hit].t) == vz) { Later v = take(c + z, vz), q = take(c, z); if (q.src == KONST || !q.own) { alone(&v); put_at(c, q); q.src = c; } put_at(q.src + f[hit].o, v); again(q, c); break; } } /* fall through */
    case P_WITH: { int z = size(T(1)), vz = size(T(0)), c = o - z - vz; Later v = take(c + z, vz), q = take(c, z); int s = at(q); regather(c, T(1), s, cell(r->s1, 0), r->i, v); break; }
    case P_AT: { int z = size(T(0)), c = o - z, i = field(f, parts(T(0), f), r->i), n = size(f[i].t); Later q = take(c, z); later_(c, n, q.src == KONST ? KONST : q.src + f[i].o, 0, q.k); break; }
    case P_TAG: { int t = cell(r->s1, 0), n = size(T(0)), c = o - n; if (lone(t)) break; room(c + 1 + n); if (size(t) == 1) { later_(c, 1, KONST, 1, r->i); break; } Later q = take(c, n); put_at(c + 1, q); q = (Later){ c, 1, KONST, 1, r->i }; put_at(c, q); break; }
    case I_REC: record_(r, o); break;
    case I_CASE: { int nc = r->ncl, any = sym("_"); if (lone(r->t)) { int k = 0, s = ty[find(ty[fields_of(r->t)].a)].sym; while (k < nc - 1 && r->cs[2*k] != s) k++; write_(&r->cl[k]); break; }
        int z = size(r->t), c = o - z, *q = calloc(nc, sizeof(int)), nq = 0, lo = r->cs[0], hi = lo, tab = 0, all = 1; flush_to(c); int s = take_at(c, z); FOR(i, nc) if (r->cs[2*i] != any) { if (r->cs[2*i] < lo) lo = r->cs[2*i]; if (r->cs[2*i] > hi) hi = r->cs[2*i]; }
        if (nc > 4 && hi - lo < 16 * nc) { opx(O_SWITCH); sl(s); raw(lo); raw(hi - lo + 1); tab = ncode; for (int i = lo; i <= hi + 1; i++) raw(-1); here(); }
        FOR(i, nc) { int p_ = 0, n = E(r->cs[2*i+1]) - c, end_ = i == nc - 1; if (tab) { for (int k = 0; k <= hi - lo + 1; k++) if (code[tab + k] < 0 && (end_ || lo + k == r->cs[2*i])) code[tab + k] = here(); } else if (!end_) { opx(O_JNTAG); sl(s); raw(r->cs[2*i]); raw(0); p_ = ncode - 1; here(); }
            later_(c, n, s + 1, 0, 0); body_(&r->cl[i]); all &= stuck; if (!end_ && !stuck) q[nq++] = jump(0); stuck = 0; land(p_); } while (nq) land(q[--nq]); here(); stuck = all; break; }
    case P_PILE: case P_STACK: case P_PACK: op(O_PILE, o, 2 + (p == P_PACK)); raw(r->a + lift); raw(p == P_PACK); last.n = 0; break;
    case P_BUILD: { facts(r); int k = mark(r->frees); write_(&r->x); if (stuck) break; rewind_(r->frees, k); int z = size(r->t), c = E(r->b) - z; tops(r->t, look(c, z)); break; }
    case P_PUSH: push_(T(1), o - size(T(0))); break;
    /* where the element will lie, which is known before it is pushed. The ref takes the value's place */
    case P_PUSHREF: { int l = T(1), v = o - size(T(0)), st = local(1); Later q = take(v, size(T(0))); int h = look(v - size(l), size(l)); again(q, v); op(O_NEXT, st, 1); sl(h); raw(packs(l) ? -1 : width(l)); last.n = 0; push_(l, v); later_(v, 1, st, 0, 0); break; }
    case P_POP: case P_EMPTY: case P_COUNT: case P_VIEW: case P_PEEK: case P_REF: case P_PUT: { int in = p == P_PEEK || p == P_REF, l = T(p == P_PUT ? 2 : in), z = size(l), sl_ = kinds(l) == SLOTS, v = p == P_PUT ? size(T(1)) : 0, c = o - in - (p == P_PUT) - v, i = in || p == P_PUT ? take_at(o-1, 1) : 0, x = v ? take_at(c, v) : c, changes = p == P_POP || p == P_EMPTY || (p == P_PUT && sl_); Later w = { .src = c - z }; if (p != P_COUNT && p != P_VIEW) writes_on(c, size(cell(r->s1, 0))); /* before its header is looked up, which may lie there */ if (changes) w = change(c - z, l); int h = changes ? w.src : look(c - z, z);
        if (p == P_COUNT) { later_(o, 1, h + !sl_, 0, 0); break; } if (p == P_VIEW) { later_(o, 2, h, 0, 0); break; } if (changes) writes_on(h, z); if (p == P_EMPTY) { put_at(h + !sl_, (Later){ 0, 1, KONST, 1, 0 }); last.n = 0; again(w, c - z); break; }
        op((p == P_POP ? O_POPB : p == P_PEEK ? O_GETB : p == P_REF ? O_REFB : O_PUTB) + form(l), c, size(cell(r->s1, 0))); sl(h); raw(width(l)); if (p != P_POP) sl(i); if (p == P_PUT) sl(x); room(c + 4); if (changes) again(w, c - z); break; }
    case P_POUR: flush(); opx(O_POUR); sl(o-6); raw(stride(elem(T(2)))); break;
    case P_SLICE: { int b = take_at(o-1, 1), a = take_at(o-2, 1), l = take_at(o-4, 2); op(O_SLICE, o-4, 2); sl(l); sl(a); sl(b); raw(stride(elem(T(2)))); break; }
    case P_LOAD: { int t = elem(T(0)), n = size(t), z = stride(t), a = 0, s = take_at(o-1, 1); if (rg[rfind(ty[find(T(0))].r)].bits & PACKY) { room(o - 1 + n); op(O_LOADP, o-1, n); sl(s); raw(layout_of(t)); break; }
        if (nx && nx->p == P_AT) { int i = field(f, parts(t, f), nx->i); a = 8 * f[i].o; n = size(f[i].t); z = 8 * n; *skip = 1; } room(o - 1 + n); op(O_LOADB + (z == 1 ? 0 : z == 8 ? 1 : 2), o-1, n); sl(s); raw(z); raw(a); break; }
    case P_STORE: { int t = T(1), n = size(t), z = stride(t), s = take_at(o-1, 1), v = take_at(o-1-n, n); opx(O_STOREB + (z == 1 ? 0 : z == 8 ? 1 : 2)); sl(v); sl(s); raw(z); break; }
    case P_FAIL: flush(); stuck = 1; if (makes(r)) { int n = size(T(0)); room(o - n + 2); opx(O_SYS); sl(o - n); raw(r->a + lift); raw(P_SHOW); raw(T(0)); opx(O_FAIL); sl(o - n); raw(1); } else { opx(O_FAIL); sl(o-2); raw(0); } break;
    case I_SCOPE: { facts(r); int k = mark(r->frees); write_(&r->x); if (!stuck) rewind_(r->frees, k); break; }
    case I_CALL: { int n = 0; Fn *g = fns[r->t]; FOR(i, r->n) n += size(T(i)); if (g->inside) { int was = shift; shift = o - n; lift += r->i; write_body(g); shift = was; lift -= r->i; break; }
        flush(); opx(O_CALL); raw(r->t); sl(o - n); raw(r->i + lift); raw(cfn); here(); break; }
    default: { int n = 0; FOR(i, r->n) n += size(T(i)); flush(); room(o - n + 4); opx(O_SYS); sl(o - n); raw(r->a + lift); raw(p); raw(p == P_SHOW ? T(0) : gives(p) ? cell(r->s1, 0) : 0); stuck = p == P_EXIT; } } }
/* a name is a place of its own only when it copies more than a list's two words */
static void write_(IRs *l) { for (int i = 0; i < l->n && !stuck; i++) { int skip = 0, up = inside; IR *r = l->v[i], *nx = i+1 < l->n ? l->v[i+1] : NULL;
    if (profile && r->who && (r->p != I_NAME || size(cell(r->s1, 0)) > 2)) { GROW(within, nwithin, cwithin); within[nwithin].up = up; within[nwithin].sym = r->who; inside = nwithin++; }
    twice = r->p == P_LET && r->v->reads == 2 && i+2 < l->n && nx->p == I_NAME && nx->v == r->v && l->v[i+2]->p == I_NAME && l->v[i+2]->v == r->v;
    ir(r, nx, &skip); inside = up; i += skip; } }
#define SHELL_ROOM (1 << 20)
static void write_fn(Fn *f, int id) { cfn = id; npatch = nlz = stuck = 0; if (id || !shell_) nloc = mx = 0; else mx = SHELL_ROOM; f->start = here(); write_body(f); if (!stuck) flush(); opx(id ? O_RET : O_HALT); room(end(f->s0)); room(end(f->s1)); if (!id && shell_ && mx > SHELL_ROOM) err("a line of the shell has room for %d words of values, and this one needs %d", SHELL_ROOM, mx);
    FOR(i, npatch) if (code[patch[i]] >= LOC) code[patch[i]] += mx - LOC; f->frame = mx + nloc; f->win = end(f->s0); f->wout = end(f->s1); }

/* ---- running ---- */
/* NOTE: A browser has no guard pages, so there each push checks its room, and a stack takes 64 MB: 32 of them must fit in
   4 GB of addresses. Alternative: 64-bit wasm, which not every browser runs. */
#ifdef __EMSCRIPTEN__
#define LANE_MB 64
#define GUARD 0
#define ROOM(to, n) do { if ((n) + 8 > room_at((char *)(to))) at_pc = pc, full(); } while (0)
#else
#define LANE_MB 512
#define GUARD ((I)1 << 20)
#define ROOM(to, n)
#endif
#define LANE_BYTES ((I)LANE_MB << 20)
#define STACK_WORDS ((I)8 << 20)
static char *lanes; static I *stack; static char **top_, **high_; static int gargc; static char **gargv;
static I room_at(const char *to) { return LANE_BYTES - (to - lanes) % (LANE_BYTES + GUARD); } /* the bytes left on the stack that this address lies on */
static int *at_pc; /* the instruction that may fail */
#ifdef SLAP_PROGRAM
static int program_at; /* a compiled program says where it is at each step that may fail */
#define AT_NOW program_at
#define CSTACK ((I)512 << 20)
#define CGUARD ((I)64 << 20) /* more than the largest frame, so none steps over it */
#else
#define AT_NOW (at_pc ? places[at_pc - code] : user_at)
#define CSTACK ((I)64 << 20)
#endif
static void stop(const char *f, va_list a) { int at = AT_NOW; head(at); vfprintf(stderr, f, a); fputc('\n', stderr); point(at); exit(1); }
static __attribute__((format(printf, 1, 2))) void die(const char *f, ...) { va_list a; va_start(a, f); stop(f, a); va_end(a); }
static void full(void) { die("out of memory: one stack passed %d MB. A loop may be keeping what each turn makes; --show lists those", LANE_MB); }
/* NOTE: The reader, the checker, print and eq recurse on the C stack, and one handler reports when it runs out.
   Alternative: a depth limit in each. It needs a number for each, and refuses a deep value that would fit. */
#ifndef __EMSCRIPTEN__
static char *cstack; /* an address in main's frame */
static void on_fault(int s, siginfo_t *i, void *u) { (void)s; (void)u; char *a = i->si_addr, m[200]; fflush(stdout);
    if (lanes && a >= lanes && a < lanes + LANES * (LANE_BYTES + GUARD)) snprintf(m, sizeof m, "-- out of memory: one stack passed %d MB. A loop may be keeping what each turn makes; --show lists those\n", LANE_MB);
#ifdef SLAP_PROGRAM
    else if (a < cstack && cstack - a < CSTACK + CGUARD) snprintf(m, sizeof m, "-- the %lld MB for calls are full: a word calls itself too deep, or a value to print or compare is nested too deep\n", CSTACK >> 20);
#endif
    else if (a < cstack && cstack - a < CSTACK) snprintf(m, sizeof m, "-- %s: this is nested too deep: a value to print or compare, a type, or a case or an if inside others\n", place(AT_NOW));
    else snprintf(m, sizeof m, "-- a bad memory address: a bug in slap\n");
    if (write(2, m, strlen(m)) < 0) _exit(2);
    _exit(1); }
/* macOS gives a forked process no second stack, so the shell calls this after each fork */
static void catch_faults(void) { static char alt[1 << 17]; sigaltstack(&(stack_t){ .ss_sp = alt, .ss_size = sizeof alt }, NULL); struct sigaction sa = {0}; sa.sa_sigaction = on_fault; sa.sa_flags = SA_SIGINFO|SA_ONSTACK; sigaction(SIGSEGV, &sa, NULL); sigaction(SIGBUS, &sa, NULL); }
#endif
static I now_ms(clockid_t c) { struct timespec t; clock_gettime(c, &t); return (I)t.tv_sec * 1000 + t.tv_nsec / 1000000; }

/* ---- files ----
   Each of these gives NULL, or "path: reason" when it fails. */
static const char *reason(const char *name, size_t n) { static char *why; const char *r = strerror(errno ? errno : EIO); why = more(why, n + strlen(r) + 3); memcpy(why, name, n); strcpy(why + n, ": "); strcat(why, r); return why; }
static const char *why_of(const char *name) { return reason(name, strlen(name)); }
/* A path as C takes it, or NULL with *why set. */
static const char *c_path(const char *path, I n, const char **why) { static char name[PATH_MAX]; if (memchr(path, 0, n)) { *why = "the path holds a NUL byte"; return NULL; } if (n >= PATH_MAX) { errno = ENAMETOOLONG; *why = reason(path, n); return NULL; } memcpy(name, path, n); name[n] = 0; return name; }
static int write_all(int fd, const char *buf, I len) { while (len) { ssize_t n = write(fd, buf, len); if (n < 0 && errno != EINTR) return -1; if (n > 0) { buf += n; len -= n; } } return 0; }
/* write replaces a regular file whole: the bytes go to a hidden file in its directory, which is renamed over it, so a crash, a full disk or a size limit
   leaves the old file. A symlink stays, and its target is replaced, with its mode and group. Where that can't be done right, the write goes in place: for a device or a
   FIFO, a file of another owner or with a second hard link, a link that leads nowhere yet, and a directory the user may not write. */
static int write_whole(const char *path, const char *buf, I len) { char real[PATH_MAX], tmp[PATH_MAX]; struct stat st; int there = realpath(path, real) != NULL, fd, bad;
    int n = (int)strlen(path), whole = n && path[n-1] == '/' ? 0 : there ? !stat(real, &st) && S_ISREG(st.st_mode) && st.st_nlink == 1 && st.st_uid == geteuid() : lstat(path, &st) < 0 && errno == ENOENT; if (there && whole && access(real, W_OK)) return -1; /* rename asks only for the directory's permission */
    const char *to = there ? real : path, *slash = strrchr(to, '/'); if (snprintf(tmp, sizeof tmp, "%.*s.slapXXXXXX", slash ? (int)(slash - to) + 1 : 0, to) >= (int)sizeof tmp) whole = 0;
    if (whole && (fd = mkstemp(tmp)) >= 0) { mode_t mask = umask(0); umask(mask);
        if (!fchmod(fd, there ? st.st_mode & 0777 : 0666 & ~mask) && (!there || !fchown(fd, (uid_t)-1, st.st_gid))) { bad = write_all(fd, buf, len) || fsync(fd); bad |= close(fd); if (!bad && !rename(tmp, to)) return 0; int er = errno; unlink(tmp); errno = er; return -1; }
        close(fd); unlink(tmp); }
    else if (whole && errno != EACCES && errno != EPERM && errno != ENAMETOOLONG) return -1;
    if ((fd = open(path, O_WRONLY|O_CREAT|O_TRUNC|O_CLOEXEC, 0666)) < 0) return -1; bad = write_all(fd, buf, len); return close(fd) | bad; }
/* Why stdout first failed, or 0: ferror stays set, and errno moves on. */
static int out_failed(void) { static int why; if (!why && ferror(stdout)) why = errno ? errno : EIO; return why; }
/* --show writes to stdout too, and shares its buffer with write, so their texts keep their order.
   NOTE: write empties the buffer each time, so that it can say whether the text went out. Alternative: empty it at the end.
   Many small writes are then 30 times as fast, but a program that runs for days learns at its end that the disk was full. */
static const char *write_file(const char *name, const char *buf, I len) { int out = !strcmp(name, "/dev/stdout"), bad; errno = 0; if (out) { fwrite(buf, 1, len, stdout); fflush(stdout); bad = errno = out_failed(); }
    else if (!strcmp(name, "/dev/stderr")) { fflush(stdout); out_failed(); errno = 0; fwrite(buf, 1, len, stderr); bad = fflush(stderr) || ferror(stderr); } else bad = write_whole(name, buf, len); return bad ? why_of(name) : NULL; }
/* NOTE: A file takes at most half of a stack, and read says 'no to a longer one, so a program can hold what it read once
   more. Alternative: fill the stack, and end the program past it. One request for a large file then ends a server.
   read wants all of a file, and read-at count bytes of it from a place on */
static const char *read_file(const char *name, int all, I from, I count, char *to, I *n) { I most = LANE_BYTES / 2, room_ = room_at(to); if (all) { from = 0; count = (I)most + 1; } *n = 0;
    if (from < 0 || count < 0 || count > (I)most + all) die("read-at: expected a place of 0 or more and 0 to %lld bytes, got place %lld and %lld bytes", most, from, count);
    struct stat st; ssize_t got = 1; int fd = open(name, O_RDONLY|O_CLOEXEC); if (fd < 0) return why_of(name); if (!all && lseek(fd, from, SEEK_SET) < 0 && (from || errno != ESPIPE)) got = -1; if (all && !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size > (off_t)most) { errno = EFBIG; got = -1; }
    while (got > 0 && *n < count) { if (*n == room_) die("%s: %s holds %lld bytes or more, and its stack has room for no more", all ? "read" : "read-at", name, room_); I ask = count - *n; got = read(fd, to + *n, ask < room_ - *n ? ask : room_ - *n); if (got > 0) *n += got; }
    if (got >= 0 && *n > most) { errno = EFBIG; got = -1; } const char *why = got < 0 ? why_of(name) : NULL; close(fd); return why; }
/* The names in a directory, as a list of texts whose bytes lie before it, in the order that the system gives them. */
static const char *list_dir(const char *name, char **to, I *n) { DIR *d = opendir(name); if (!d) return why_of(name); char *p = *to; I room_ = room_at(p), used_ = 0; *n = 0;
    /* readdir returns NULL at the end and on an error, and only an error sets errno. Each name goes down with its NUL, so a second walk finds them */
    for (struct dirent *e; errno = 0, (e = readdir(d));) { if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue; I k = strlen(e->d_name) + 1; if (used_ + k + 16 * (*n + 1) + 8 > room_) die("ls: %s holds %lld names or more, and its stack has room for no more", name, *n); memcpy(p + used_, e->d_name, k); used_ += k; ++*n; }
    int er = errno; closedir(d); errno = er; if (er) return why_of(name); I *l = (I *)(((U)(p + used_) + 7) & ~(U)7); for (I i = 0; i < *n; i++) { l[2*i] = (I)p; l[2*i+1] = (I)strlen(p); p += l[2*i+1] + 1; } *to = (char *)l; return NULL; }
/* each directory on the way too, and one that is there already is fine, so a second run does the same */
static const char *make_dir(char *name) { if (!*name) { errno = ENOENT; return why_of(name); } for (char *p = name + 1; ; p++) if (!*p || *p == '/') { char c = *p; struct stat st; *p = 0; if (mkdir(name, 0777)) { int er = errno, none = stat(name, &st), dir = !none && S_ISDIR(st.st_mode); if (er != EEXIST) errno = er; else if (!none) errno = ENOTDIR; if (!dir || (er != EEXIST && er != EISDIR && er != EROFS)) return why_of(name); } *p = c; if (!c) return NULL; } }

#ifndef __EMSCRIPTEN__
/* ---- sockets ----
   One that is connected never blocks: each call tries, and then waits for the socket until its own deadline. A peer that reads or sends a trickle
   can't hold it longer, as a timeout on each step would let it. A listener does block, since accept waits for clients. */
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0 /* A peer that hangs up must make send give 'no, not raise SIGPIPE. macOS has no MSG_NOSIGNAL, and Linux has no SO_NOSIGPIPE. */
#endif
static __attribute__((format(printf, 2, 3))) int net_no(const char **why, const char *f, ...) { static char b[512]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a); *why = b; return -1; }
static int sock_setup(int fd) {
#ifdef SO_NOSIGPIPE
    int one = 1; if (setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one) < 0) return -1;
#endif
    int fl = fcntl(fd, F_GETFL, 0); return fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) < 0 || fcntl(fd, F_SETFD, FD_CLOEXEC) < 0 ? -1 : 0; } /* no command that the program runs gets it */
/* Waits until fd can be read or written, or until the time end, which gives 0. A signal doesn't end the wait */
static int wait_for(int fd, short want, I end) { for (;;) { I left_ = end - now_ms(CLOCK_MONOTONIC); struct pollfd p = { fd, want, 0 }; int r = left_ > 0 ? poll(&p, 1, left_) : 0; if (r >= 0 || errno != EINTR) return r; } }
static SSL **tls_of; static int tls_cap; static SSL *tls_get(int fd) { return fd < tls_cap ? tls_of[fd] : NULL; } /* The TLS session of each socket connect-tls made, by fd; NULL for a plain socket. */
/* Why the TLS call that returned r failed, from OpenSSL's own strings. It names a fatal error once; later calls on that session find an empty queue. */
static const char *tls_why(SSL *s, int r) { static char why[256]; long v = SSL_get_verify_result(s); unsigned long e = ERR_get_error(); int k = SSL_get_error(s, r); if (v != X509_V_OK) { snprintf(why, sizeof why, "certificate verify failed: %s", X509_verify_cert_error_string(v)); return why; }
    if (e) return ERR_reason_error_string(e) ? ERR_reason_error_string(e) : "an unnamed OpenSSL error"; return k == SSL_ERROR_SYSCALL ? errno ? strerror(errno) : "the peer closed the connection without close_notify, so the data may be cut" : k == SSL_ERROR_ZERO_RETURN ? "the peer ended the TLS session" : "the TLS session failed earlier; close the socket"; }
/* Sends or receives some bytes, or ends a handshake, by the time end. Gives how many, 0 when the peer has closed, or -1 with *why set.
   OpenSSL sends with write(2), which raises SIGPIPE when the peer has gone: MSG_NOSIGNAL can't reach it, so the signal is ignored while it runs. */
static ssize_t io(int p, int fd, char *buf, size_t n, I end, const char *late, const char **why) { SSL *s = tls_get(fd); for (;;) { ssize_t r; short want = p == P_RECV ? POLLIN : POLLOUT;
        if (s) { int m = n > INT_MAX ? INT_MAX : (int)n; void (*was_)(int) = signal(SIGPIPE, SIG_IGN); ERR_clear_error(); errno = 0; r = p == P_SEND ? SSL_write(s, buf, m) : p == P_RECV ? SSL_read(s, buf, m) : SSL_connect(s); int k = r > 0 ? 0 : SSL_get_error(s, r); want = k == SSL_ERROR_WANT_READ ? POLLIN : k == SSL_ERROR_WANT_WRITE ? POLLOUT : 0;
            if (r <= 0 && !want && !(p == P_RECV && k == SSL_ERROR_ZERO_RETURN)) *why = tls_why(s, r); signal(SIGPIPE, was_); if (*why) return -1; if (r > 0 || !want) return r > 0 ? r : 0; }
        else { r = p == P_SEND ? send(fd, buf, n, MSG_NOSIGNAL) : recv(fd, buf, n, 0); if (r > 0 || (!r && p == P_RECV)) return r; if (errno != EAGAIN && errno != EWOULDBLOCK) { *why = strerror(errno); return -1; } }
        int w = wait_for(fd, want, end); if (w <= 0) { *why = w ? strerror(errno) : late; return -1; } } }
static void port_ok(const char *who_, I port) { if (port < 0 || port > 65535) die("%s: port %lld is outside 0-65535", who_, port); }
/* A connected socket, or -1. One deadline covers every address, and the handshake of connect-tls. getaddrinfo waits as long as the system resolver does. */
static I tcp_connect(int p, const char *text_, I hlen, I port, const char **why) { const char *w = words[p][0]; I end = now_ms(CLOCK_MONOTONIC) + 10000; port_ok(w, port); char host[256], ps[16]; struct addrinfo hints = { .ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM }, *res; int fd = -1, er = 0; socklen_t l = sizeof er;
    if (hlen > 255 || memchr(text_, 0, hlen)) return net_no(why, "%s: a host name has at most 255 bytes and no NUL byte", w); memcpy(host, text_, hlen); host[hlen] = 0; snprintf(ps, sizeof ps, "%lld", port);
    int no_host = getaddrinfo(host, ps, &hints, &res); if (no_host) return net_no(why, "%s: cannot resolve %s: %s", w, host, gai_strerror(no_host));
    for (struct addrinfo *a = res; a && fd < 0; a = a->ai_next) { fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol); if (fd < 0) { er = errno; continue; } int r = sock_setup(fd) || connect(fd, a->ai_addr, a->ai_addrlen) ? errno : 0;
        if (r == EINPROGRESS) { int n = wait_for(fd, POLLOUT, end); r = n < 0 ? errno : !n ? ETIMEDOUT : getsockopt(fd, SOL_SOCKET, SO_ERROR, &er, &l) < 0 ? errno : er; } if (r) { er = r; close(fd); fd = -1; if (r == ETIMEDOUT) break; } }
    freeaddrinfo(res); if (fd < 0) return er == ETIMEDOUT ? net_no(why, "%s: %s:%s timed out after 10 s", w, host, ps) : net_no(why, "%s: cannot connect to %s:%s: %s", w, host, ps, strerror(er)); if (p == P_CONNECT) return fd;
    static SSL_CTX *ctx; if (!ctx) { ctx = SSL_CTX_new(TLS_client_method()); if (!ctx || !SSL_CTX_set_min_proto_version(ctx, TLS1_2_VERSION) || !SSL_CTX_set_default_verify_paths(ctx)) { const char *rs = ERR_reason_error_string(ERR_get_error()); die("connect-tls: OpenSSL cannot set up a TLS client: %s", rs ? rs : "no reason given"); }
        SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL); SSL_CTX_set_mode(ctx, SSL_MODE_ENABLE_PARTIAL_WRITE|SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER); }
    SSL *s = SSL_new(ctx); if (!s) die("connect-tls: out of memory for a TLS session"); if (fd >= tls_cap) { int c = tls_cap; tls_of = more(tls_of, (tls_cap = fd + 64) * sizeof *tls_of); memset(tls_of + c, 0, (tls_cap - c) * sizeof *tls_of); }
    /* An IP address is checked against the certificate's IP names and sends no SNI (RFC 6066). */
    unsigned char ip[16]; int is_ip = inet_pton(AF_INET, host, ip) == 1 || inet_pton(AF_INET6, host, ip) == 1; X509_VERIFY_PARAM *names = SSL_get0_param(s); const char *bad = NULL; tls_of[fd] = s;
    if (!SSL_set_fd(s, fd)) bad = "OpenSSL refused the socket"; else if (is_ip ? !X509_VERIFY_PARAM_set1_ip_asc(names, host) : !SSL_set_tlsext_host_name(s, host) || !X509_VERIFY_PARAM_set1_host(names, host, 0)) bad = "OpenSSL cannot check a certificate against this host name: it takes ASCII labels, no trailing dot, at most 255 bytes";
    else io(p, fd, NULL, 0, end, "the connect and the handshake took more than 10 s", &bad); if (!bad) return fd; net_no(why, "connect-tls: %s:%s: %s", host, ps, bad); SSL_free(s); tls_of[fd] = NULL; close(fd); return -1; }
/* Ends a socket's TLS session, with close_notify when the peer still listens, then closes it. */
static int sock_close(int fd) { SSL *s = tls_get(fd); if (s) { void (*was_)(int) = signal(SIGPIPE, SIG_IGN); SSL_shutdown(s); ERR_clear_error(); signal(SIGPIPE, was_); SSL_free(s); tls_of[fd] = NULL; } return close(fd); }
static I tcp_listen(I port, const char **why) { port_ok("listen", port); int fd = socket(AF_INET, SOCK_STREAM, 0), on = 1; if (fd < 0) { *why = strerror(errno); return -1; } fcntl(fd, F_SETFD, FD_CLOEXEC); setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK), .sin_port = htons((uint16_t)port) }; if (!bind(fd, (struct sockaddr *)&a, sizeof a) && !listen(fd, 128)) return fd; net_no(why, "listen: port %lld: %s", port, strerror(errno)); close(fd); return -1; }
/* A client that resets before accept is done with it makes accept fail, with ECONNABORTED or EPROTO (Linux passes pending network errors through; see accept(2)) or EINVAL while the
   socket still listens, or macOS then refuses socket options on it with EINVAL or ECONNRESET. That connection is gone, so accept takes the next one. Only a fault of the host makes a million in a row */
static I tcp_accept(int sfd, const char **why) { for (int aborts = 1; ; aborts++) { int fd = accept(sfd, NULL, NULL), on = 0; socklen_t l = sizeof on; if (fd >= 0 && !sock_setup(fd)) return fd; int er = errno; if (fd >= 0) close(fd);
        int gone = fd >= 0 ? er == EINVAL || er == ECONNRESET : er == ECONNABORTED || er == EPROTO || (er == EINVAL && !getsockopt(sfd, SOL_SOCKET, SO_ACCEPTCONN, &on, &l) && on); if (!gone) { *why = strerror(er); return -1; } if (aborts == 1000000) return net_no(why, "%d clients in a row reset before accept; the last: %s", aborts, strerror(er)); } }
#endif
/* ---- the window ----
   NOTE: event gives the next event, as pop gives the next element, and 'no once the window is closed. Alternative:
   show, which runs a body for each event. It takes over the program's loop, and an emulator that must finish a slow
   step first then keeps its own copy of what came meanwhile.
   The canvas has one pixel for each point of the window and four greys, 0 black to 3 white. With no event waiting,
   event shows the canvas, waits for the next frame and gives 'tick. A headless run gets one 'resize, then ticks. */
static const char *event_names[] = { "tick", "keydown", "keyup", "text", "mousedown", "mouseup", "mousemove", "resize" };
typedef struct { int k; I a, b; char text[64]; } Event; /* k: a place in event_names, -1 for the end, or WAIT until the browser has drawn */
#define WAIT -2
static uint8_t *canvas; static int canvas_w = -1, canvas_h, closed; static I frame_;
static void canvas_size(int w, int h) { free(canvas); canvas = NULL; canvas_w = w > 0 ? w : 0; canvas_h = h > 0 ? h : 0; size_t n = (size_t)canvas_w * canvas_h; if (n && !(canvas = calloc(n, 1))) die("event: out of memory for a canvas of %d by %d", w, h); }
/* v: x y w h colour. Clipped before it draws, so a far or huge rectangle costs nothing. */
static void fill_rect(const I *v) { if (canvas_w < 0) die("rect: there is no canvas yet. The first event makes it"); if ((U)v[4] > 3) die("rect: colour %lld is not 0 to 3", v[4]);
    if (v[2] <= 0 || v[3] <= 0) return; I xe, ye; if (__builtin_add_overflow(v[0], v[2], &xe)) xe = INT64_MAX; if (__builtin_add_overflow(v[1], v[3], &ye)) ye = INT64_MAX;
    I x0 = v[0] < 0 ? 0 : v[0], x1 = xe < canvas_w ? xe : canvas_w, y0 = v[1] < 0 ? 0 : v[1], y1 = ye < canvas_h ? ye : canvas_h; if (x0 < x1) for (I r = y0; r < y1; r++) memset(canvas + r * canvas_w + x0, v[4], (x1 - x0)); }
#ifdef SLAP_SDL
static SDL_Window *window; static SDL_Renderer *renderer; static SDL_Texture *texture;
#define SDL(what, ok) do { if (!(ok)) die("event: %s: %s", what, SDL_GetError()); } while (0)
static Event resized(void) { Event v = { .k = 7 }; int w, h; SDL_GetWindowSize(window, &w, &h); canvas_size(w, h); if (texture) SDL_DestroyTexture(texture); texture = NULL;
    if (canvas) SDL("SDL_CreateTexture", texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGB24, SDL_TEXTUREACCESS_STREAMING, w, h)); v.a = canvas_w; v.b = canvas_h; return v; }
static Event open_window(void) { SDL_Rect b; SDL("SDL_Init", SDL_Init(SDL_INIT_VIDEO) >= 0); SDL("SDL_GetDisplayUsableBounds", SDL_GetDisplayUsableBounds(0, &b) >= 0);
    SDL("SDL_CreateWindow", window = SDL_CreateWindow("slap", b.x, b.y, b.w, b.h, SDL_WINDOW_BORDERLESS|SDL_WINDOW_RESIZABLE)); SDL_StartTextInput(); /* sdl2-compat over SDL3 does not start it */
#ifdef __APPLE__
    SDL_SysWMinfo i; SDL_VERSION(&i.version); if (SDL_GetWindowWMInfo(window, &i)) ((void (*)(id, SEL, BOOL))objc_msgSend)((id)i.info.cocoa.window, sel_getUid("setHasShadow:"), NO);
#endif
    SDL("SDL_CreateRenderer", renderer = SDL_CreateRenderer(window, -1, 0)); return resized(); }
static void present(void) { SDL_RenderClear(renderer); if (texture) { void *to; int pitch; SDL("SDL_LockTexture", !SDL_LockTexture(texture, NULL, &to, &pitch));
        for (int y = 0; y < canvas_h; y++) { uint8_t *d = (uint8_t *)to + y * pitch, *c = canvas + (size_t)y * canvas_w; for (int x = 0; x < canvas_w; x++) { d[3*x] = d[3*x+1] = d[3*x+2] = (uint8_t)(c[x] * 85); } }
        SDL_UnlockTexture(texture); SDL_RenderCopy(renderer, texture, NULL, NULL); } SDL_RenderPresent(renderer); }
static Event window_event(void) { if (!window) return open_window(); SDL_Event e; Event v = {0};
    while (SDL_PollEvent(&e)) switch (e.type) {
        case SDL_QUIT: closed = 1; SDL_DestroyWindow(window); SDL_Quit(); return (Event){ .k = -1 };
        case SDL_WINDOWEVENT: { int w, h; if (e.window.event != SDL_WINDOWEVENT_SIZE_CHANGED) break; SDL_GetWindowSize(window, &w, &h); if (w == canvas_w && h == canvas_h) break; return resized(); }
        case SDL_KEYDOWN: case SDL_KEYUP: v.k = e.type == SDL_KEYDOWN ? 1 : 2; v.a = e.key.keysym.sym; return v;
        case SDL_TEXTINPUT: v.k = 3; snprintf(v.text, sizeof v.text, "%s", e.text.text); return v;
        /* the event's own point: SDL_GetMouseState is already past the events still waiting */
        case SDL_MOUSEBUTTONDOWN: case SDL_MOUSEBUTTONUP: v.k = e.type == SDL_MOUSEBUTTONDOWN ? 4 : 5; v.a = e.button.x; v.b = e.button.y; return v;
        case SDL_MOUSEMOTION: v.k = 6; v.a = e.motion.x; v.b = e.motion.y; return v; }
#ifdef __EMSCRIPTEN__
    static int drawn; if (!drawn) { present(); drawn = 1; v.k = WAIT; return v; } drawn = 0; v.a = frame_++; return v; }
#else
    present(); SDL_Delay(16); v.a = frame_++; return v; }
#endif
#endif
/* NOTE: play puts the audio after what the speakers still have, and an empty text stops them. Alternative: play replaces
   what sounds. A player that decodes a chunk at a time would then leave gaps. Another rate than the last one drops what
   is left of it, and SDL turns any rate into the hardware's. Headless, nothing sounds and nothing is ever left. */
#ifdef SLAP_SDL
static SDL_AudioDeviceID speakers; static I speakers_rate;
#endif
static void play(I rate, const char *pcm, I n) { if (n && (rate < 8000 || rate > 384000)) die("play: expected a rate of 8000 to 384000 Hz, got %lld", rate);
    if (n % 4) die("play: expected whole frames of 4 bytes, a 16-bit left and then right sample, got %lld bytes", n);
#ifdef SLAP_SDL
    if (headless) return; if (!n) { if (speakers) SDL_ClearQueuedAudio(speakers); return; }
    if (speakers && speakers_rate != rate) { SDL_CloseAudioDevice(speakers); speakers = 0; }
    if (!speakers) { SDL_AudioSpec want = { .freq = rate, .format = AUDIO_S16LSB, .channels = 2, .samples = 2048 }; if (SDL_InitSubSystem(SDL_INIT_AUDIO) < 0 || !(speakers = SDL_OpenAudioDevice(NULL, 0, &want, NULL, 0))) die("play: no audio output at %lld Hz: %s", rate, SDL_GetError());
        speakers_rate = rate; SDL_PauseAudioDevice(speakers, 0); }
    if (SDL_QueueAudio(speakers, pcm, (Uint32)n) < 0) die("play: %lld bytes: %s", n, SDL_GetError());
#else
    (void)pcm;
#endif
}
/* The bytes that the device has not taken yet. Its own buffer of 2048 frames counts as played */
static I queued(void) {
#ifdef SLAP_SDL
    if (speakers) return SDL_GetQueuedAudioSize(speakers);
#endif
    return 0; }
static Event next_event(void) { if (closed) return (Event){ .k = -1 };
#ifdef SLAP_SDL
    if (!headless) return window_event();
#endif
    if (canvas_w < 0) { canvas_size(640, 480); return (Event){ .k = 7, .a = 640, .b = 480 }; } return (Event){ .a = frame_++ }; }

/* The POISON build tests the checker: it overwrites what is given back, and stops when a program breaks a rule of
   memory that the checker should have proved, whether or not the output shows it. */
#ifdef POISON
#define TEST(x) x
static char pile_open[LANES], *ends[LANES]; /* whether a pile is open there, and where its finished lists end */
static int lane_of(I p) { char *a = (char *)p; return a < lanes || a >= lanes + LANES * (LANE_BYTES + GUARD) ? -1 : (int)((a - lanes) / (LANE_BYTES + GUARD)); }
static void reads(I p, I bytes) { int l = lane_of(p); if (l >= 0 && bytes && !pile_open[l] && (char *)p + bytes > top_[l]) die("this reads memory that was given back: a bug in slap"); }
static void writes(I p) { int l = lane_of(p); if (l >= 0 && (char *)p < ends[l]) die("this changes a finished list: a bug in slap"); }
/* A test sets SHOTS to a number of ticks and EVENTS to places like "3 text abc": the events that come before a tick. After each
   tick comes a hash of the canvas, and after the last one the window closes. Gives 0 when it is the next tick's turn */
static void shot(void) { U h = 14695981039346656037u, x = 0; for (size_t i = 0, n = (size_t)canvas_w * canvas_h; i < n; i += 8) { memcpy(&x, canvas + i, n - i < 8 ? n - i : 8); h = (h ^ x) * 1099511628211u; h ^= h >> 32; } printf("shot %016llx\n", h); }
static int scripted(Event *v) { static const char *s; static int ticked; if (!getenv("SHOTS") || canvas_w < 0) return 0; if (!s) s = getenv("EVENTS") ? getenv("EVENTS") : ""; if (ticked) shot(); ticked = 0;
    int at, used; char name[16]; if (sscanf(s, "%d %15s%n", &at, name, &used) != 2 || at != frame_) { ticked = frame_ < atoi(getenv("SHOTS")); *v = (Event){ .k = -1 }; closed = !ticked; return closed; }
    *v = (Event){0}; while (strcmp(event_names[v->k], name)) v->k++; s += used + 1; int n = strcspn(s, "\n"); if (v->k == 3) snprintf(v->text, sizeof v->text, "%.*s", n, s); else sscanf(s, "%lld %lld", (long long *)&v->a, (long long *)&v->b);
    if (v->k == 7) canvas_size(v->a, v->b); s += n + 1; return 1; }
static void played(I rate, const char *pcm, I n) { U h = 14695981039346656037u; for (I i = 0; i < n; i++) h = (h ^ (unsigned char)pcm[i]) * 1099511628211u; if (getenv("SHOTS")) printf("play %lld %lld %016llx\n", rate, n, h); }
#else
#define TEST(x)
#endif
/* a text that reads back as d in the fewest digits that %g finds, with a point, so it never reads as an int. A float holds 15 digits, and fewer below 2^-1022. A nan prints as nan
   on every system: glibc puts a minus before a negative one */
static const char *float_text(double d) { static char b[40]; if (d != d) return "nan"; for (int p = fabs(d) < 0x1p-1022 ? 1 : 15; p <= 17; p++) { snprintf(b, 40, "%.*g", p, d); if (strtod(b, NULL) == d) break; } if (!strpbrk(b, ".eni")) strcat(b, ".0"); return b; }
/* The syntax is checked here, since strtod also takes blanks, hex, inf and nan. A number past the largest float, or
   closer to 0 than the smallest, is refused. to is room for the text and the 0 that strtod needs after it */
static int text_float(const char *s, I n, char *to, double *d) { const char *p = s, *end = s + n, *from; int some = 0;
#define DIGITS from = p; while (p < end && *p >= '0' && *p <= '9') p++; if (p == from) return 0;
    p += p < end && *p == '-'; DIGITS if (p < end && *p == '.') { p++; DIGITS } for (from = s; from < p; from++) some |= *from >= '1' && *from <= '9';
    if (p < end && (*p == 'e' || *p == 'E')) { p++; p += p < end && (*p == '-' || *p == '+'); DIGITS } if (p != end) return 0;
    memcpy(to, s, n); to[n] = 0; *d = strtod(to, NULL); return !isinf(*d) && (*d != 0 || !some); }
/* The C library decodes, so this file holds no UTF-8 decoder. macOS's mbrtowc takes surrogates and code points past U+10FFFF,
   which are no UTF-8, so the decoded value is checked. Gives the index of the first bad byte, or -1 */
static I utf8_bad(const char *s, I n) { static locale_t loc; const char *names[] = { "en_US.UTF-8", "C.UTF-8", "UTF-8" }; for (int i = 0; i < 3 && !loc; i++) loc = newlocale(LC_CTYPE_MASK, names[i], (locale_t)0);
    if (!loc) die("str-utf8: expected one of the locales en_US.UTF-8, C.UTF-8 or UTF-8 on this system, got none. Run `locale -a` and install one");
    locale_t old = uselocale(loc); mbstate_t st; memset(&st, 0, sizeof st); I at = 0;
    while (at < n) { wchar_t c; size_t r = mbrtowc(&c, s + at, (n - at), &st); if (r == (size_t)-1 || r == (size_t)-2 || (c >= 0xD800 && c <= 0xDFFF) || (unsigned long)c > 0x10FFFF) break; at += r ? (I)r : 1; }
    uselocale(old); return at < n ? at : -1; }
/* ---- the system around a program ---- */
/* seconds since 1970 for a time at UTC. timegm carries a month, a day or an hour past its end over into the next, so nothing here needs arithmetic of its own.
   It gives -1 for a second of 1969 too, and sets the weekday only when it knows the time */
static int day_at(I y, I m, I day, I h, I min, I s, I *t) { I v[6] = { y, m, day, h, min, s }; for (int i = 0; i < 6; i++) if (v[i] < -10000000 || v[i] > 10000000) return 0;
    struct tm d = { .tm_year = (int)(y - 1900), .tm_mon = (int)m, .tm_mday = (int)day, .tm_hour = (int)h, .tm_min = (int)min, .tm_sec = (int)s, .tm_wday = -1 }; *t = (I)timegm(&d); return d.tm_wday >= 0; }
/* macOS counts no year before 1900, so no platform does. The first check keeps a day on each side for the time zone, and the year settles it */
static int at_time(I s, int local, struct tm *d) { if (s < -2209075200 || s > 253402387199) return 0; time_t t = (time_t)s; return (local ? localtime_r(&t, d) : gmtime_r(&t, d)) && d->tm_year >= 0 && d->tm_year <= 8099; }
#ifndef __EMSCRIPTEN__
static char *run_; /* the program's file after --run, or NULL when the program itself comes on stdin */
extern char **environ;
/* NOTE: A command gets its words as they are, and no shell reads them. Alternative: one text for sh. A name with a blank or a ; in it then runs as something else.
   NOTE: Its input and output lie in files without a name, so neither side waits for the other. Alternative: pipes. They need a loop over all three. What it prints is then here sooner, and nothing in slap could see that.
   A command that runs past its time, or prints more than a quarter of a stack, is killed, but not what it started itself. Its code is 128 and the signal when one ended it, as a shell has it */
static const char *command(const char **w, I n, const char *in, size_t nin, I most, I *d, int l, char **L) { static char msg[300]; const char *why = NULL; int fd[3] = { -1, -1, -1 }, st = 0, er; pid_t kid = 0, got = 0; I z[3] = {0}, full_ = LANE_BYTES / 4;
#define CANT(...) (snprintf(msg, sizeof msg, __VA_ARGS__), why = msg)
#define LONG "%.200s: printed more than %lld bytes", v[0], full_
    if (n < 1) die("command: expected a program and its words, got an empty list"); if (most < 1) die("command: expected a time of at least 1 ms, got %lld", most);
    char **v = memset(more(NULL, (n + 1) * sizeof *v), 0, (n + 1) * sizeof *v); FOR(i, n) { size_t m = (I)w[2*i+1]; if (memchr(w[2*i], 0, m)) why = "a word of the command holds a NUL byte"; v[i] = memcpy(more(NULL, m + 1), w[2*i], m); v[i][m] = 0; }
    for (int i = 0; i < 3 && !why; i++) { char name[] = "/tmp/slapXXXXXX"; int t = mkstemp(name); if (t >= 0) { unlink(name); fd[i] = fcntl(t, F_DUPFD_CLOEXEC, 3); close(t); } if (fd[i] < 0) CANT("no temporary file for the command: %s", strerror(errno)); } /* past 2, since a dup2 onto itself leaves one closed in the command */
    if (!why && (write_all(fd[0], in, nin) || lseek(fd[0], 0, SEEK_SET))) CANT("the command's input can't be kept: %s", strerror(errno));
    if (!why) { fflush(stdout); posix_spawn_file_actions_t a; posix_spawnattr_t at_; sigset_t s; sigemptyset(&s); sigaddset(&s, SIGPIPE); sigaddset(&s, SIGXFSZ); posix_spawn_file_actions_init(&a); posix_spawnattr_init(&at_); posix_spawnattr_setsigdefault(&at_, &s); posix_spawnattr_setflags(&at_, POSIX_SPAWN_SETSIGDEF);
        FOR(i, 3) posix_spawn_file_actions_adddup2(&a, fd[i], i); er = posix_spawnp(&kid, v[0], &a, &at_, v, environ); posix_spawn_file_actions_destroy(&a); posix_spawnattr_destroy(&at_); if (er) CANT("%.200s: %s", v[0], strerror(er)); }
#define SIZES() FOR(i, 3) { struct stat o; z[i] = i && !fstat(fd[i], &o) ? o.st_size : 0; }
    if (!why) { I end = now_ms(CLOCK_MONOTONIC) + most; for (unsigned nap = 100; !why && (!(got = waitpid(kid, &st, WNOHANG)) || (got < 0 && errno == EINTR)); nap += nap < 10000 ? nap : 0) { SIZES() if (now_ms(CLOCK_MONOTONIC) >= end) CANT("%.200s: timed out after %lld ms", v[0], most); else if (z[1] > full_ || z[2] > full_) CANT(LONG); else usleep(nap); }
        if (why) { kill(kid, SIGKILL); while (waitpid(kid, &st, 0) < 0 && errno == EINTR) {} } else if (got < 0) die("command: lost sight of %s: %s", v[0], strerror(errno)); }
    if (!why) { SIZES() if (z[1] > full_ || z[2] > full_) CANT(LONG); } for (int i = 1; i < 3 && !why; i++) { char *to = L[l]; if (z[i] + 8 > room_at(to)) full(); if (pread(fd[i], to, z[i], 0) != z[i]) die("command: what %s printed can't be read back", v[0]); L[l] = to + z[i]; d[i == 1 ? 4 : 2] = (I)to; }
    if (!why) { d[1] = WIFSIGNALED(st) ? 128 + WTERMSIG(st) : WEXITSTATUS(st); d[3] = z[2]; d[5] = z[1]; } /* 'code, 'err and 'out */
    FOR(i, n) free(v[i]); free(v); FOR(i, 3) if (fd[i] >= 0) close(fd[i]); return why; }
#endif
/* ---- values ----
   The text of a value goes to to_, on a stack, and to stdout for the shell, which shows what lies there */
static char *to_; static void emit_n(const char *s, I n) { if (!to_) { fwrite(s, 1, n, stdout); return; } if (n + 8 > room_at(to_)) full(); memcpy(to_, s, n); to_ += n; }
static void emits(const char *s) { emit_n(s, strlen(s)); }
/* One element into a pack, and out of one: each gives the place after it. */
static __attribute__((noinline)) unsigned char *pack_in(const int *k, const I *v, unsigned char *p, const unsigned char *from) { for (;;) { if (*k == K_END) return p; int n = k[2]; const I *w = v + k[1]; switch (*k) {
    case K_WORDS: memcpy(p, w, 8 * n); p += 8 * n; k += 3; break;
    case K_BYTES: FOR(i, n) *p++ = (unsigned char)w[i]; k += 3; break;
    case K_REF: FOR(i, n) { U to = (U)w[i], d = (U)p - to; if (to >= (U)from && to < (U)p) { for (; d > 127; d >>= 7) *p++ = (unsigned char)(d | 128); *p++ = (unsigned char)d; } else { *p++ = 0; memcpy(p, &to, 8); p += 8; } } k += 3; break;
    case K_TAG: { int i = 0; while (i < n && k[4+2*i] != *w) i++; if (i == n) die("push: a tag that the pack's type lacks: a bug in slap"); *p++ = (unsigned char)i; const int *then = layouts + k[3], *in = layouts + k[5+2*i]; if (*then == K_END) k = in; else { p = pack_in(in, v, p, from); k = then; } break; }
    case K_SLOTS: { memcpy(p, w, 8); p += 8; FOR(i, *w) p = pack_in(k + 4, w + 1 + i * n, p, from); k = layouts + k[3]; break; } } } }
static __attribute__((noinline)) const unsigned char *pack_out(const int *k, const unsigned char *p, I *v) { for (;;) { if (*k == K_END) return p; int n = k[2]; I *w = v + k[1]; switch (*k) {
    case K_WORDS: TEST(reads((I)p, 8 * n);) memcpy(w, p, 8 * n); p += 8 * n; k += 3; break;
    case K_BYTES: TEST(reads((I)p, n);) FOR(i, n) w[i] = *p++; k += 3; break;
    case K_REF: FOR(i, n) { U at_ = (U)p, d = 0; int c = 128; for (int by = 0; c & 128; by += 7) { TEST(reads((I)p, 1);) c = *p++; d |= (U)(c & 127) << by; } if (d) w[i] = (I)(at_ - d); else { TEST(reads((I)p, 8);) memcpy(w + i, p, 8); p += 8; } } k += 3; break;
    case K_TAG: { TEST(reads((I)p, 1);) int i = *p++; TEST(if (i >= n) die("a pack holds a tag that its type lacks: a bug in slap");) *w = k[4+2*i]; const int *then = layouts + k[3], *in = layouts + k[5+2*i]; if (*then == K_END) k = in; else { p = pack_out(in, p, v); k = then; } break; }
    case K_SLOTS: { TEST(reads((I)p, 8);) memcpy(w, p, 8); p += 8; FOR(i, *w) p = pack_out(k + 4, p, w + 1 + i * n); k = layouts + k[3]; break; } } } }
/* The elements of a container of type t, one at a time. Those of a list of bytes and of a pack come by tmp */
typedef struct { int e, z, form, lay; I n, *tmp; const char *p; } Seq;
static Seq seq_of(int t, const I *v) { Seq s = { .e = elem(t), .lay = nlayouts, .form = packs(t) ? 4 : form(t) }; s.z = s.form == 3 ? 8 * size(s.e) : stride(s.e); s.n = s.form == 3 ? v[0] : v[1]; s.p = s.form == 3 ? (const char *)(v + 1) : (const char *)v[0]; if (s.form == 4) layout_of(s.e); else if (s.form != 3) { TEST(reads(v[0], s.z * s.n);) } s.tmp = more(NULL, sizeof(I) * size(s.e) + 8); return s; }
static const I *next_of(Seq *s) { const char *p = s->p; if (s->form == 4) { s->p = (const char *)pack_out(layouts + s->lay, (const unsigned char *)p, s->tmp); return s->tmp; } s->p += s->z; if (s->form) return (const I *)p; *s->tmp = *(const unsigned char *)p; return s->tmp; }
static void done_with(Seq *s) { nlayouts = s->lay; free(s->tmp); }
/* NOTE: print shows a text as text when each byte is printable ASCII, and as its numbers otherwise. Alternative: write the
   bytes as they are, as out and say do. A stranger's text could then forge a line of a log, or steer the terminal. */
static int plain(const char *p, I n) { for (I i = 0; i < n; i++) if (p[i] < 32 || p[i] > 126) return 0; return 1; }
static void prt(int t, const I *v, int in) { t = fields_of(t); int k = ty[t].k; char b[32]; Field f[256]; double d;
    switch (k) { case T_INT: case T_BYTE: emit_n(b, snprintf(b, sizeof b, "%lld", *v)); break; case T_BOOL: emits(*v ? "true" : "false"); break; case T_FLT: memcpy(&d, v, 8); emits(float_text(d)); break; case T_SYM: emits("'"); emits(syms[*v]); break; case T_REF: emits("ref"); break;
    case T_SEQ: { Seq s = seq_of(t, v); if (!s.form && plain(s.p, s.n)) { if (in) emits("\""); emit_n(s.p, s.n); if (in) emits("\""); } else { emits("["); for (I i = 0; i < s.n; i++) { if (i) emits(" "); prt(s.e, next_of(&s), 1); } emits("]"); } done_with(&s); break; }
    case T_REC: { int n = parts(t, f); emits("{"); FOR(i, n) { emits(i ? " '" : "'"); emits(syms[f[i].s]); emits(" "); prt(f[i].t, v + f[i].o, 1); } emits("}"); break; }
    case T_TAG: { int n = parts(t, f), l = lone(t), i = l || !n ? 0 : field(f, n, *v); if (i < n) { prt(f[i].t, v + !l, 1); emits(" '"); emits(syms[f[i].s]); } break; } default: emits("{}"); } }
static int eqv(int t, const I *a, const I *b) { t = fields_of(t); Field f[256];
    switch (ty[t].k) { case T_FLT: { double p, q; memcpy(&p, a, 8); memcpy(&q, b, 8); return p == q; }
    case T_SEQ: { Seq p = seq_of(t, a), q = seq_of(t, b); q.lay = p.lay; int ok = p.n == q.n; if (ok && !p.form) ok = !memcmp(p.p, q.p, p.n); else for (I i = 0; ok && i < p.n; i++) { const I *x = next_of(&p); ok = eqv(p.e, x, next_of(&q)); } done_with(&q); done_with(&p); return ok; }
    case T_REC: { int n = parts(t, f); FOR(i, n) if (!eqv(f[i].t, a + f[i].o, b + f[i].o)) return 0; return 1; }
    case T_TAG: { int n = parts(t, f), l = lone(t), i = l || !n ? 0 : field(f, n, *a); return (l || *a == *b) && (i == n || eqv(f[i].t, a + !l, b + !l)); } case T_VAR: return 1; default: return *a == *b; } }

/* ---- the words of the run time ----
   d is where a word's arguments lie, and its answer goes there. What it writes goes on stack l. One that gives an either with a text for its 'no gives the reason back, or NULL */
static char *bytes_to(int l, char **L, const char *s, I n) { char *p = L[l]; if (n + 8 > room_at(p)) full(); memcpy(p, s, n); L[l] = p + n; return p; }
static I *words_at(int l, char **L) { return (I *)(L[l] = (char *)(((U)L[l] + 7) & ~(U)7)); }
static inline double D(I v) { double d; memcpy(&d, &v, 8); return d; } static inline I B(double d) { I v; memcpy(&v, &d, 8); return v; }
static int waits; /* an event that the page must draw for first */
static const char *sys(int p, I *d, int l, char **L, int t) { const char *why = NULL, *name; static int oks, nos; if (!oks) { oks = sym("ok"); nos = sym("no"); } char *to = L[l]; I n = 0; struct tm m; I when = 0;
#define TEXT(at_, s, n_) do { size_t n__ = n_; d[at_] = (I)bytes_to(l, L, s, n__); d[(at_)+1] = (I)n__; } while (0)
    switch (p) {
    case P_SHOW: to_ = to; prt(t, d, 0); d[0] = (I)to; d[1] = to_ - to; L[l] = to_; to_ = NULL; return NULL;
    case P_STRFLT: { double v; TEST(reads(d[0], d[1]);) int ok = text_float((char *)d[0], d[1], to, &v); d[0] = ok ? oks : nos; if (ok) d[1] = B(v); return NULL; }
    case P_UTF8: { TEST(reads(d[0], d[1]);) I bad = utf8_bad((char *)d[0], d[1]); if (bad < 0) { d[2] = d[1]; d[1] = d[0]; } else d[1] = bad; d[0] = bad < 0 ? oks : nos; return NULL; }
    case P_ARGS: { I h[512]; if (gargc > 256) die("args: %d arguments; the limit is 256", gargc); FOR(i, gargc) { h[2*i+1] = (I)strlen(gargv[i]); h[2*i] = (I)bytes_to(l, L, gargv[i], strlen(gargv[i])); } I *q = words_at(l, L); memcpy(q, h, 16 * gargc); L[l] = (char *)(q + 2*gargc); d[0] = (I)q; d[1] = gargc; return NULL; }
    case P_MILLIS: case P_POSIX: d[0] = now_ms(p == P_POSIX ? CLOCK_REALTIME : CLOCK_MONOTONIC); return NULL;
    case P_DATETIME: case P_CALENDAR: case P_POSIXUTC: case P_POSIXLOCAL: {
        if (p == P_DATETIME) { time_t s = time(NULL); if (s == (time_t)-1 || !localtime_r(&s, &m)) die("datetime: the system clock cannot be read"); }
        else if (p == P_CALENDAR) { if (!day_at(d[0], d[1], d[2], 0, 0, 0, &when) || !at_time(when, 0, &m)) die("calendar: expected a day in the years 1900 to 9999, got year %lld, month %lld (0 is January), day %lld", d[0], d[1], d[2]); }
        else if (!at_time(d[0] / 1000 - (d[0] % 1000 < 0), p == P_POSIXLOCAL, &m)) die("%s: expected a time in the years 1900 to 9999, as milliseconds since 1970, got %lld", words[p][0], d[0]);
        static const char *names[] = { "year", "month", "day", "hour", "minute", "second", "weekday", "yearday", "dst" }; I w[9] = { (I)m.tm_year + 1900, m.tm_mon, m.tm_mday, m.tm_hour, m.tm_min, m.tm_sec, m.tm_wday, m.tm_yday, m.tm_isdst > 0 };
        Field f[256]; int k = parts(t, f); FOR(i, 9) d[f[field(f, k, sym(names[i]))].o] = w[i]; return NULL; }
    case P_UTCPOSIX: if (!day_at(d[0], d[1], d[2], d[3], d[4], d[5], &when) || !at_time(when, 0, &m)) die("utc-posix: expected a time in the years 1900 to 9999, got year %lld, month %lld (0 is January), day %lld, %lld:%lld:%lld", d[0], d[1], d[2], d[3], d[4], d[5]); d[0] = when * 1000; return NULL;
    /* NOTE: The kernel's own source, and 256 bytes at most, as getentropy has it. Alternative: a seed for random. Whoever sees a few of its numbers knows the next ones */
    case P_ENTROPY: { char b[256]; if (d[0] < 1 || d[0] > 256) die("entropy: expected 1 to 256 bytes, got %lld", d[0]); if (getentropy(b, d[0])) die("entropy: the system gives no random bytes: %s", strerror(errno)); TEXT(0, b, d[0]); return NULL; }
    case P_EVENT: { Event v; TEST(if (!scripted(&v))) v = next_event(); if (v.k == WAIT) { waits = 1; return NULL; } d[0] = v.k < 0 ? nos : oks; if (v.k < 0) return NULL; d[1] = sym(event_names[v.k]); if (v.k == 3) TEXT(2, v.text, strlen(v.text)); else { d[2] = v.k == 7 ? v.b : v.a; if (v.k > 3) d[3] = v.k == 7 ? v.a : v.b; } return NULL; } /* {'h 'w} and {'x 'y} */
    case P_RECT: fill_rect(d); return NULL;
    case P_PLAY: TEST(reads(d[1], d[2]); played(d[0], (char *)d[1], d[2]);) play(d[0], (char *)d[1], d[2]); return NULL;
    case P_QUEUED: d[0] = queued(); return NULL;
    case P_SLEEP: { I ms = d[0]; if (ms < 0 || ms > 86400000) die("sleep: expected 0 to 86400000 ms, which is a day, got %lld", ms); fflush(stdout); struct timespec s = { (time_t)(ms / 1000), (long)(ms % 1000) * 1000000 }; while (nanosleep(&s, &s) && errno == EINTR) {} return NULL; }
    case P_ENVVAR: { char *key = memcpy(more(NULL, d[1] + 1), (char *)d[0], d[1]), *v; key[d[1]] = 0; v = !memchr(key, 0, d[1]) && *key && !strchr(key, '=') ? getenv(key) : NULL; free(key); d[0] = v ? oks : nos; if (v) TEXT(1, v, strlen(v)); return NULL; }
    /* what was printed is written, and cannot fail unseen, in stdout_check */
    case P_EXIT: if (d[0] < 0 || d[0] > 255) die("exit: expected a code from 0 to 255, got %lld", d[0]); if (shell_) die("exit: this is the shell, and ^D leaves it"); exit((int)d[0]);
#ifndef __EMSCRIPTEN__
    case P_READLINE: { if (!run_ && !shell_) die("read-line: the program itself came on stdin, so nothing else can. Run it as slap --run file.slap"); fflush(stdout); char *q = to; int c; errno = 0; I most = room_at(to);
        while ((c = getc(stdin)) != EOF && c != '\n') { if ((q - to) + 8 >= most) full(); *q++ = (char)c; } if (ferror(stdin)) die("read-line: stdin: %s", strerror(errno)); if (c == EOF && q == to) { d[0] = nos; return NULL; } L[l] = q; d[0] = oks; d[1] = (I)to; d[2] = q - to; return NULL; }
    case P_COMMAND: why = command((const char **)d[0], d[1], (char *)d[2], d[3], d[4], d, l, L); break;
    case P_CLOSE: if (sock_close(*d)) die("close: socket %lld: %s", *d, strerror(errno)); return NULL;
    case P_CONNECT: case P_TLS: d[1] = tcp_connect(p, (char *)d[0], d[1], d[2], &why); break;
    case P_LISTEN: d[1] = tcp_listen(d[0], &why); break;
    /* a word that takes a socket leaves it there, and its answer above it */
    case P_ACCEPT: d[2] = tcp_accept(*d, &why); d++; break;
    case P_RECV: { I most = d[1]; I room_ = room_at(to); if (most < 1) die("recv: expected at least 1 byte to ask for, got %lld", most); if (!room_) die("recv: its stack has no room left"); if (most > 65536) most = 65536; /* in one call */
        ssize_t got = io(p, *d++, to, most < room_ ? most : room_, now_ms(CLOCK_MONOTONIC) + 30000, "timed out after 30 s", &why); if (!why) { L[l] = to + got; d[1] = (I)to; d[2] = got; } break; }
    case P_SEND: { I end = now_ms(CLOCK_MONOTONIC) + 30000, sent = 0; while (sent < d[2] && !why) sent += io(p, *d, (char *)d[1] + sent, (d[2] - sent), end, "timed out after 30 s", &why); d++; break; }
#endif
    default: if (!(name = c_path((char *)d[0], d[1], &why))) break;
        if (p == P_WRITE) why = write_file(name, (char *)d[2], d[3]); else if (p == P_DELETE) { if (remove(name)) why = why_of(name); } else if (p == P_MAKEDIR) why = make_dir((char *)name);
        else if (p == P_LS) { I many; why = list_dir(name, &to, &many); if (!why) { L[l] = to + 16 * many; d[1] = (I)to; d[2] = many; } }
        else if (p == P_READ || p == P_READAT) { why = read_file(name, p == P_READ, d[2], d[3], to, &n); if (!why) { L[l] = to + n; d[1] = (I)to; d[2] = (I)n; } }
        else { struct stat st; if (stat(name, &st)) why = why_of(name); else {
#ifdef __APPLE__
            struct timespec c = st.st_mtimespec;
#else
            struct timespec c = st.st_mtim;
#endif
            d[1] = (I)c.tv_sec * 1000 + c.tv_nsec / 1000000; d[2] = S_ISDIR(st.st_mode); d[3] = (I)st.st_size; } } } /* 'changed, 'dir and 'size */
    d[0] = why ? nos : oks; if (why) TEXT(1, why, strlen(why)); return NULL; }

/* ---- running ---- */
typedef struct { int *pc; I *fp; char **L; Fn *f; I *to; } Call;
/* where the program goes on. In a browser, event leaves vm with 1 to let the page draw, and the next frame calls it again */
static struct { int *pc; I *fp; char **L; Call *cs; int nc; } held;
/* ---- the profile ----
   NOTE: A thread sets ticked once in each millisecond, and the next op charges the time to the op before it. Alternative:
   a timer's signal. macOS holds it back until the program enters the kernel, so an op that touches new memory gets the
   time of the ones before it. Second alternative: read the clock at each op. That takes longer than most ops do. A plain run never comes here. */
typedef struct { int up, sym, kid, next; U ns; } Spot; static Spot *spots; static int nspots = 1, cspots; /* a tree of call paths, from 0, the program */
static volatile sig_atomic_t ticked; static U charged; static struct { int *pc, nc; Call *cs; } was; /* the op that runs now, and the calls around it */
/* recursion folds: a word that is on the path already is that place on it. So does if right inside if, which a later clause of a chain is */
static int spot(int n, int s) { if (spots[n].sym == s && s == sym("if")) return n; if (!is_prim(s)) for (int a = n; a; a = spots[a].up) if (spots[a].sym == s) return a;
    for (int k = spots[n].kid; k; k = spots[k].next) if (spots[k].sym == s) return k;
    if (nspots == cspots) spots = realloc(spots, sizeof *spots * (cspots *= 2)); spots[nspots] = (Spot){ n, s, 0, spots[n].kid, 0 }; return spots[n].kid = nspots++; }
static int spot_in(int n, int w) { return w ? spot(spot_in(n, within[w].up), within[w].sym) : n; }
static void charge(void) { struct timespec t; clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t); U now = (U)t.tv_sec * 1000000000u + (U)t.tv_nsec; ticked = 0; int n = 0;
    if (was.pc) { for (int i = 0; i < was.nc; i++) n = spot_in(n, insides[was.cs[i].pc - 5 - code]); n = spot_in(n, insides[was.pc - code]); spots[n].ns += now - charged; } charged = now; }
static void path_text(int n) { if (spots[n].up) { path_text(spots[n].up); fputc(';', stderr); } fputs(n ? syms[spots[n].sym] : "(program)", stderr); }
static void report(void) { charge(); fflush(stdout); for (int n = 0; n < nspots; n++) if (spots[n].ns) { path_text(n); fprintf(stderr, " %llu\n", spots[n].ns); } }
static void *ticks(void *none) { for (struct timespec ms = { 0, 1000000 };;) { nanosleep(&ms, NULL); ticked = 1; } return none; }
static void start_profile(void) {
    spots = calloc((cspots = 1024), sizeof *spots); pthread_t t;
    int er = pthread_create(&t, NULL, ticks, NULL); if (er) err("--profile can't start its clock: %s", strerror(er));
    charge(); atexit(report); }
static inline __attribute__((always_inline)) void get_(I *d, const char *q, I z) { if (z == 1) *d = *(const unsigned char *)q; else for (I k = 0; k < z / 8; k++) d[k] = ((const I *)q)[k]; }
static inline __attribute__((always_inline)) void set_(char *q, const I *v, I z) { if (z == 1) *(unsigned char *)q = (unsigned char)*v; else for (I k = 0; k < z / 8; k++) ((I *)q)[k] = v[k]; }
static int vm(void) {
#define X(n) &&Z_##n,
    static void *const real[] = { OPS(X) }; static void *lab[] = { OPS(X) }; /* for a profile, each op goes through Z_STEP */
#undef X
    if (profile) for (size_t i = 0; i < sizeof lab / sizeof *lab; i++) lab[i] = &&Z_STEP;
    int nc = held.nc, *pc = held.pc; I *fp = held.fp, *G = stack + mx; char **L = held.L; Call *cs = held.cs; int oks = sym("ok"), nos = sym("no");
    if (fns[0]->frame > (int)STACK_WORDS / 2) err("the program's values and names need %d words, and the most is %d", fns[0]->frame, (int)STACK_WORDS / 2);
#define NEXT goto *lab[*pc]
#define F(i) fp[pc[i]]
#define DIE at_pc = pc, die
#define INT(n, x) Z_##n: { I a = F(2), b = F(3); F(1) = (I)(x); pc += 4; NEXT; } Z_##n##K: { I a = F(2), b = pc[3]; F(1) = (I)(x); pc += 4; NEXT; }
#define TEST_OF(n, x) INT(n, x) Z_J##n: { I a = F(2), b = F(3); pc = x ? pc + 5 : code + pc[4]; NEXT; } Z_J##n##K: { I a = F(2), b = pc[3]; pc = x ? pc + 5 : code + pc[4]; NEXT; }
#define FLOAT(n, x) Z_##n: { double a = D(F(2)), b = D(F(3)); F(1) = x; pc += 4; NEXT; }
#define ONE(n, x) Z_##n: { double a = D(F(2)); F(1) = B(x); pc += 3; NEXT; }
/* One text for the four forms of an op on a container: h is its header, c how many it holds, q its first element, and z the bytes of each. slots_ says that they lie in the value itself */
#define FORM(n, zs, hs, cs_, qs, s_, ...) Z_##n: { const I z = zs; I *h = &F(2), *c = cs_; char *q = (char *)(qs); enum { slots_ = s_ }; (void)c; __VA_ARGS__ NEXT; }
#define FORMED(n, ...) FORM(n##B, 1, h, h + 1, h[0], 0, __VA_ARGS__) FORM(n##1, 8, h, h + 1, h[0], 0, __VA_ARGS__) FORM(n##N, pc[3], h, h + 1, h[0], 0, __VA_ARGS__) FORM(n##F, pc[3], h, h, h + 1, 1, __VA_ARGS__)
/* the i-th of a container, for the word that x does with its place. Past the end, the answer is a 'no of how many there are, and which was asked for */
#define PLACE(x) { I i = F(4), m = *c, *d = &F(1); if ((U)i >= (U)m) { d[0] = nos; d[1] = m; d[2] = i; } else { q += i * z; x d[0] = oks; } }
    NEXT;
    Z_MOVI: F(1) = (I)((U)(uint32_t)pc[2] | (U)(uint32_t)pc[3] << 32); pc += 4; NEXT;
    Z_MOV1: F(1) = F(2); pc += 3; NEXT;
    Z_MOV2: { I a = F(2), b = fp[pc[2]+1]; F(1) = a; fp[pc[1]+1] = b; pc += 3; NEXT; }
    Z_MOVN: memmove(&F(1), &F(2), sizeof(I) * pc[3]); pc += 4; NEXT;
    Z_MOVG: { I *d = &F(1), *s = G + pc[2]; FOR(i, pc[3]) d[i] = s[i]; pc += 4; NEXT; }
    Z_SWAP1: { I t = F(1); F(1) = F(2); F(2) = t; pc += 3; NEXT; }
    Z_SWAPN: { I *p = &F(1), t[600]; int a = pc[2], b = pc[3], n = a + b; if (a <= 600) { memcpy(t, p, sizeof(I) * a); memmove(p, p + a, sizeof(I) * b); memcpy(p + b, t, sizeof(I) * a); } else FOR(k, 3) /* turn round the whole, then each part */
        for (int i = k == 2 ? b : 0, j = (k == 1 ? b : n) - 1; i < j; i++, j--) { I x = p[i]; p[i] = p[j]; p[j] = x; }
        pc += 4; NEXT; }
    Z_STR: F(1) = (I)strs[pc[2]].w; fp[pc[1]+1] = strs[pc[2]].n; pc += 3; NEXT;
    INT(ADD, (U)a + (U)b) INT(SUB, (U)a - (U)b) INT(MUL, (U)a * (U)b) INT(BAND, a & b) INT(BOR, a | b) INT(BXOR, a ^ b) TEST_OF(LT, (a < b)) TEST_OF(GE, (a >= b)) TEST_OF(EQ, (a == b)) TEST_OF(NE, (a != b))
    INT(SHL, b < 0 || b > 63 ? (DIE("shl: a shift by %lld", b), 0) : (U)a << b) INT(SHR, b < 0 || b > 63 ? (DIE("shr: a shift by %lld", b), 0) : (U)a >> b)
#define NO_DIV (!b || (b == -1 && a == INT64_MIN))
    INT(DIV, NO_DIV ? (DIE("div: %lld by %lld", a, b), 0) : a / b - (a % b < 0 ? b > 0 ? 1 : -1 : 0)) INT(MOD, NO_DIV ? (DIE("mod: %lld by %lld", a, b), 0) : (U)(a % b) + (a % b < 0 ? b > 0 ? (U)b : -(U)b : 0))
    FLOAT(FADD, B(a + b)) FLOAT(FSUB, B(a - b)) FLOAT(FMUL, B(a * b)) FLOAT(FDIV, B(a / b)) FLOAT(ATAN2, B(atan2(a, b))) FLOAT(FLT, a < b) FLOAT(FGE, a >= b) ONE(NEG, a * -1.0) ONE(SQRT, __builtin_sqrt(a)) ONE(EXP, exp(a)) ONE(LOG, log(a))
    Z_ITOF: F(1) = B((double)F(2)); pc += 3; NEXT;
    Z_FTOI: { double d = D(F(2)); if (!(d >= -9223372036854775808.0 && d < 9223372036854775808.0)) DIE("ftoi: %g does not fit an int", d); F(1) = (I)d; pc += 3; NEXT; }
    Z_ITOB: { I v = F(2); if ((U)v > 255) DIE("itob: %lld is not a byte: 0 to 255", v); F(1) = v; pc += 3; NEXT; }
    Z_EQM: { I *a = &F(2), *b = &F(3); F(1) = a[1] == b[1] && !memcmp((void*)a[0], (void*)b[0], (a[1] * pc[4])); pc += 5; NEXT; }
    Z_EQT: at_pc = pc; F(1) = eqv(pc[4], &F(2), &F(3)); pc += 5; NEXT;
    Z_JMP: pc = code + pc[1]; NEXT;
    Z_JZ: pc = F(1) ? pc + 3 : code + pc[2]; NEXT;
    Z_JNZ: pc = F(1) ? code + pc[2] : pc + 3; NEXT;
    Z_JNTAG: pc = F(1) == pc[2] ? pc + 4 : code + pc[3]; NEXT;
    Z_SWITCH: { U k = (U)F(1) - (U)pc[2]; if (k > (U)pc[3]) k = (U)pc[3]; pc = code + pc[4 + k]; NEXT; }
    Z_ADR: { I *h = &F(2), n = h[0]; F(1) = (I)(h + 1); fp[pc[1]+1] = n; pc += 3; NEXT; }
    FORMED(EACH, if (*c) { TEST(at_pc = pc; reads((I)q, z);) --*c; h[0] += z; get_(&F(1), q, z); pc = code + pc[4]; } else pc += 5;)
    FORMED(LOAD, q += pc[4]; TEST(at_pc = pc; reads((I)q, z);) get_(&F(1), q, z); pc += 5;)
    FORMED(STORE, TEST(at_pc = pc; writes((I)q); reads((I)q, z);) set_(q, &F(1), z); pc += 4;)
    FORMED(PUSH, if (slots_ && *c == pc[4]) DIE("push: all %d slots are full", pc[4]); q += *c * z; if (!slots_) { ROOM(q, z); } set_(q, &F(1), z); ++*c; pc += 5;)
    FORMED(ALL, I *l = &F(1), n = l[1], b = n * z; TEST(at_pc = pc; reads(l[0], b);) if (slots_ && n > pc[4] - *c) DIE("push: %lld more do not fit in %d slots that hold %lld", n, pc[4], *c); q += *c * z; if (!slots_ && b + 8 > room_at(q)) at_pc = pc, full(); if (n) memcpy(q, (char *)l[0], b); *c += n; pc += 5;)
    FORMED(POP, I *d = &F(1); if (!*c) d[0] = nos; else { q += --*c * z; get_(d + 1, q, z); d[0] = oks; } pc += 4;)
    FORMED(GET, PLACE(TEST(at_pc = pc; reads((I)q, z);) get_(d + 1, q, z);) pc += 5;)
    FORMED(PUT, PLACE(TEST(at_pc = pc; writes((I)q);) set_(q, &F(5), z);) pc += 6;)
    FORMED(REF, PLACE(d[1] = (I)q;) pc += 5;)
    Z_EACHP: { I *s = &F(2); if (!s[1]) { pc += 5; NEXT; } TEST(at_pc = pc;) s[1]--; s[0] = (I)pack_out(layouts + pc[3], (unsigned char *)s[0], &F(1)); pc = code + pc[4]; NEXT; }
    Z_LOADP: TEST(at_pc = pc;) pack_out(layouts + pc[3], (unsigned char *)F(2), &F(1)); pc += 4; NEXT;
    /* an element takes no more than nine bytes for each of its words, which a ref to another place does. Past the guard pages a write could miss them, so a large one checks its room */
    Z_PUSHP: { I *h = &F(2); I most = 9 * (I)pc[3] + 8; if (most > GUARD && most > room_at((char *)h[2])) at_pc = pc, full(); TEST(at_pc = pc;) h[2] = (I)pack_in(layouts + pc[4], &F(1), (unsigned char *)h[2], (unsigned char *)h[0]); h[1]++; pc += 5; NEXT; }
    Z_NEXT: { I *h = &F(2); F(1) = pc[3] < 0 ? h[2] : h[0] + h[1] * pc[3]; pc += 4; NEXT; }
    Z_PILE: TEST(at_pc = pc; if (pile_open[&L[pc[2]] - top_]++) die("two piles are open on one stack: a bug in slap");) { I *h = &F(1); h[0] = (I)words_at(pc[2], L); h[1] = 0; if (pc[3]) h[2] = h[0]; pc += 4; NEXT; }
    Z_TOP: { char *t = (char *)F(2) + fp[pc[2]+1] * pc[3]; L[pc[1]] = t; TEST(int l = (int)(&L[pc[1]] - top_); pile_open[l] = 0; ends[l] = t;) if (t > high_[&L[pc[1]] - top_]) high_[&L[pc[1]] - top_] = t; pc += 4; NEXT; }
    Z_POUR: { I *q = &F(1), *h = q + 2, a = q[4], b = q[5], z = pc[2]; if (a < 0 || b < a || b > q[1]) DIE("pour: %lld to %lld of a pile of %lld", a, b, q[1]); char *to = (char *)h[0] + h[1] * z; I n = (b - a) * z; TEST(at_pc = pc; reads(q[0] + a * z, n);) if (n + 8 > room_at(to)) at_pc = pc, full(); if (n) memcpy(to, (char *)q[0] + a * z, n); h[1] += b - a; pc += 3; NEXT; }
    Z_SLICE: { I *l = &F(2), a = F(3), b = F(4), p = l[0], n = l[1]; if (a < 0 || b < a || b > n) DIE("slice: %lld to %lld of a list of %lld", a, b, n); F(1) = p + a * pc[5]; fp[pc[1]+1] = b - a; pc += 6; NEXT; }
    /* Two slots, element by element. What it gives may lie on either of the two. So 8 at a time go through t, which the C compiler makes vector instructions of */
#define EIGHTS(x) { I i = 1; for (; i + 7 <= k; i += 8) { I t[8]; for (int j = 0; j < 8; j++) t[j] = (I)(x); memcpy(d + i, t, sizeof t); } for (int j = 0; i <= k; i++) d[i] = (I)(x); d[0] = k; }
#define LANES_OF(n, word, x) Z_##n: { I *d = &F(1), *p = &F(2), *q = &F(3), k = p[0]; if (k != q[0]) DIE(word ": expected slots that hold as many on both sides, got %lld and %lld", k, q[0]); EIGHTS(x) pc += 4; NEXT; }
#define a_ p[i+j]
#define b_ q[i+j]
    LANES_OF(LADD, "add", (U)a_ + (U)b_) LANES_OF(LSUB, "sub", (U)a_ - (U)b_) LANES_OF(LMUL, "mul", (U)a_ * (U)b_) LANES_OF(LLT, "below", a_ < b_) LANES_OF(LFADD, "add", B(D(a_) + D(b_))) LANES_OF(LFSUB, "sub", B(D(a_) - D(b_))) LANES_OF(LFMUL, "mul", B(D(a_) * D(b_))) LANES_OF(LFLT, "below", D(a_) < D(b_))
    Z_PICK: { I *d = &F(1), *m = &F(2), *p = &F(3), *q = &F(4), k = m[0], z = pc[5]; if (k != p[0] || k != q[0]) DIE("pick: expected slots that hold as many in all three, got %lld, %lld and %lld", k, p[0], q[0]);
        if (z == 1) EIGHTS(m[i+j] ? a_ : b_) else { for (I i = 0; i < k; i++) if (!m[1+i]) memcpy(p + 1 + i*z, q + 1 + i*z, z * sizeof(I)); memmove(d, p, (1 + k*z) * sizeof(I)); } pc += 6; NEXT; }
    Z_SYS: at_pc = pc; sys(pc[3], &F(1), pc[2], L, pc[4]); if (waits) { waits = 0; held.pc = pc; held.fp = fp; held.L = L; held.nc = nc; return 1; } pc += 5; NEXT;
    /* in a word of the prelude, it fails at the nearest call outside. Z_CALL is 5 long */
    Z_FAIL: { int at_ = places[pc - code]; for (int k = nc; !at_ && k; ) at_ = places[cs[--k].pc - 5 - code]; head(at_); if (pc[2]) fputs("fail got ", stderr); fwrite((void *)F(1), 1, fp[pc[1]+1], stderr); fputc('\n', stderr); point(at_); exit(1); }
    Z_MARK: { I *s = &F(1); for (unsigned m = (unsigned)pc[2]; m; m &= m-1) *s++ = (I)L[__builtin_ctz(m)]; pc += 3; NEXT; }
    Z_REWIND: { I *s = &F(1); for (unsigned m = (unsigned)pc[2]; m; m &= m-1) { char **t = &L[__builtin_ctz(m)], *to = (char *)*s++; if (*t > high_[t - top_]) high_[t - top_] = *t;
        TEST(at_pc = pc; if (*t < to) die("a release went up: a bug in slap"); memset(to, 0xbd, (*t - to)); if (ends[t - top_] > to) ends[t - top_] = to;)
        *t = to; } pc += 3; NEXT; }
    Z_CALL: { Fn *f = fns[pc[1]]; I *nf = fp + fns[pc[4]]->frame, *ar = &F(2); if (nc == 1000000) DIE("'%s: %d calls are open, which is the most. A word calls itself too deep", syms[f->v->b->sym], nc);
        if (nf + f->frame + 600 > stack + STACK_WORDS) DIE("'%s needs %d words of the stack, and %lld of %lld are left with %d calls open", syms[f->v->b->sym], f->frame + 600, (I)(stack + STACK_WORDS - nf), STACK_WORDS, nc); FOR(i, f->win) nf[i] = ar[i]; cs[nc++] = (Call){ pc + 5, fp, L, f, ar }; L += pc[3]; fp = nf; pc = code + f->start; NEXT; }
    Z_RET: nc--; FOR(i, cs[nc].f->wout) cs[nc].to[i] = fp[i]; pc = cs[nc].pc; fp = cs[nc].fp; L = cs[nc].L; NEXT;
    Z_HALT: return 0;
    Z_STEP: if (ticked) charge(); was.pc = pc; was.nc = nc; was.cs = cs; goto *real[*pc]; }

/* NOTE: A word here is a verb where it can be, since names never shadow. Alternative: nouns like size. Each is then taken from every program. */
static const char *PRELUDE =
    "(=x) =drop  (=x x x) =dup  (false eq) =not  (swap lt) =gt  (swap ge) =le  (eq not) =neq\n"
    "(1 add) =inc  (1 sub) =dec  (=b =a a b lt (b) (a) if) =max  (=b =a a b lt (a) (b) if) =min  (=hi =lo lo max hi min) =clamp  (=hi =lo =x x lo ge x hi le and) =within\n"
    /* what is left at the end is a zero, which loses its minus, the least int, or a nan */
    "(=x x neg =y {(x y lt) (y) (y x lt) (x) (y x sub x add)} if) =abs  (=x {(x 0 lt) (-1) (0 x lt) (1) (0)} if) =sign\n"
    /* C's division, which rounds toward 0. div leaves a rest that is never negative */
    "(=b =a a b div a 0 lt a b mod 0 neq and (b sign add) () if) =quot\n"
    /* C's floor and round, down to the sign of a 0. 2^104 is the square of 2^52: a float past that has no fraction */
    "(=x x x mul 20282409603651670423947251286016.0 lt (x ftoi itof =whole {(x whole lt) (whole 1.0 sub) (whole x lt) (whole) (x)} if) (x) if) =floor\n"
    "(=x x x mul 20282409603651670423947251286016.0 lt (x ftoi itof =whole x whole sub =rest\n"
    "  {(rest 0.5 ge) (whole 1.0 add) (-0.5 rest ge) (whole 1.0 sub) (whole 0.0 eq) (x 0.0 mul) (whole)} if) (x) if) =round\n"
    "(() if) =when  (=f =n 0 (dup n lt) (=i i f apply i inc) while drop) =for\n"
    /* a list or slots, which are values: count and peek leave what they look at, and so take a pile and a stack too */
    "(count swap drop) =len  (peek swap drop) =get  ((push) each) =append  (=b =a pile (a append b append) build) =cat\n"
    "(#ok) =ok  (#no) =no  ({} no) =none  (=f {'ok (f apply) 'no (no)} case) =then  (=f {'ok () 'no (f apply)} case) =else  (get (fail) else) =nth\n"
    "(0 add show) =int-str  (1.0 mul show) =float-str\n"
    "(() (\"assertion failed: expected true, got false\" fail) if) =assert\n"
    /* ['a 'a]: what a program got, and what it should be */
    "(=want =got got want eq () (\"expect: \" {'expected want 'got got} show cat fail) if) =expect\n"
    /* the first place from i on whose element passes, or the length. any and every run no body after the element that settles them.
       NOTE: They still walk to the end, with each. Alternative: seek. It stops there, but takes 6 times as long when nothing settles them.
       NOTE: every, since many programs have a list that they call all. Alternative: all. Each of them then needs another name. */
    "(=f =i =xs xs len =n i (dup n lt (dup xs swap nth f apply not) (false) if) (inc) while) =seek\n"
    "(=f =xs false xs (=x (true) (x f apply) if) each) =any  (=f =xs true xs (=x (x f apply) (false) if) each) =every\n"
    "(=f =xs pile (xs (f apply push) each) build) =map  (=f =xs pile (xs (=x x f apply (x push) when) each) build) =filter\n"
    /* ('i let 'x let ...) each-at: each element, and its place above it. xs (f) i edit-at: the element there, as edit for a field */
    "(=f =xs 0 xs (swap =i i f apply i inc) each drop) =each-at  (=i =f i peek (fail) else f apply i put (fail) else drop) =edit-at  (=xs pile (xs append) build) =list  (0 swap (add) each) =sum\n"
    "(=xs xs len =n pile (n (=i xs n i sub dec get (fail) else push) for) build) =reverse\n"
    "(=b =a pile (a (dup b lt) (=i i push i inc) while drop) build) =range  (=n =x pile (n (drop x push) for) build) =repeat\n"
    /* at most n elements, as many as there are */
    "(=n =xs xs 0 n xs len min slice) =take  (=n =xs xs len =size xs n size min size slice) =skip\n"
    "(=p p len take p eq) =starts-with  (=p =xs xs xs len p len sub 0 max skip p eq) =ends-with\n"
    /* where the second list first starts in the first */
    "(=what =in what len =n in len n sub =last\n"
    " 0 (dup last le (dup in swap dup n add slice what neq) (false) if) (inc) while dup last gt (drop none) (ok) if) =find\n"
    "(find {'ok (drop true) 'no (drop false)} case) =has\n"
    /* the parts between the places where the second list lies in the first: n + 1 parts for n places. join puts them together again */
    "(=sep =xs sep len =n n 0 eq (\"split: expected a separator of at least 1 element, got none\" fail) when\n"
    " pile (0 true (dup) (drop =from xs from skip =rest rest sep find {'ok (=i rest i take push from i add n add true) 'no (drop rest push 0 false)} case) while drop drop) build) =split\n"
    "(=sep =parts pile (parts (0 gt (sep) (sep 0 take) if swap =part append part append) each-at) build) =join\n"
    /* NOTE: A merge sort in slap, whose body says whether one element goes before another. Alternative: qsort in C. It is some
       20 times as fast on ints, and knows no other order. Two halves of one pile take turns as source and target, from runs of
       1, 2, 4 ... elements. The right one goes first only when it must, so equal elements keep their order. */
    "(=before =xs xs len =n pile (xs append xs append 0 1 (dup n lt) (=w =from n from sub =to\n"
    "  0 (dup n lt) (=lo lo w add n min =mid mid w add n min =hi lo mid lo (dup hi lt) (=k =j =i\n"
    "    {(i mid ge) (false) (j hi ge) (true) (from i add peek (fail) else =a from j add peek (fail) else =b b a before apply not)} if =left\n"
    "    from left (i) (j) if add peek (fail) else =v v to k add put (fail) else drop left (i inc j) (i j inc) if k inc) while drop drop drop hi) while drop\n"
    "  to w 2 mul) while drop swap) build =both =from both from dup n add slice) =sort\n"
    /* the elements from one place to another of a pile or a stack that goes on changing: a new list */
    "(=b =a pile (a b pour) build) =copy-out\n"
    /* by a number that a body makes of each element: in order, and the first of those with the most */
    "(=key (=b =a a key apply =m b key apply =n m n lt) sort) =sort-by\n"
    "(=key =xs xs len 0 eq (none) (xs 0 nth key apply =first 0 first 1 xs len range (=i =most =best xs i nth key apply =k k most gt (i k) (best most) if) each drop xs swap nth ok) if) =max-by\n"
    /* each element of a pile, a stack or slots, changed in place */
    "(=f count (=i i peek (fail) else f apply i put (fail) else drop) for) =update\n"
    /* splitmix64 (Steele, Lea & Flood 2014): a seed and n give the next seed and a number from 0 to n - 1. Not for secrets.
       NOTE: The seed is a value of the program. Alternative: a primitive that hides it. A run could then not be repeated. */
    "(=n n 1 lt (\"random: expected at least 1, got \" n int-str cat fail) when -7046029254386353131 add dup dup 30 shr 17179869183 band bxor -4658895280553007687 mul dup 27 shr 137438953471 band bxor\n"
    " -7723592293110705685 mul dup 31 shr 8589934591 band bxor 1 shr 9223372036854775807 band n mod) =random\n"
    /* [str str] [bool]: whether a read, a write or an ls failed, for this reason, because the path names no file.
       NOTE: read's 'no holds a text, as each parser's does, so then can join them. Alternative: a tag 'missing. Each read then needs a clause for it before a parser can follow. */
    "(=path =why [\"No such file or directory\" \"Not a directory\" \"File name too long\"] (=part why path \": \" cat part cat eq) any) =is-missing\n";
/* the words of the platforms that are slap */
static const char *PLATFORM_WORDS =
    /* print is show say, so it stops when stdout is closed */
    "(\"/dev/stdout\" swap write (fail) else drop) =out  (\"\\n\" cat out) =say  (show say) =print  (\"/dev/stderr\" swap \"\\n\" cat write (fail) else drop) =warn\n"
    "(=c 0 0 1000000 1000000 c rect) =clear  (=f (event {'ok (f apply true) 'no (drop false)} case) () while) =events\n";
static void loops(IRs *l) { FOR(i, l->n) { IR *r = l->v[i]; loops(&r->x); loops(&r->y); FOR(k, r->ncl) loops(&r->cl[k]); if ((r->p != P_WHILE && r->p != P_EACH) || !r->at) continue; facts(r); if (!r->inner) continue; int t = turn_keeps(r); const char *w = words[r->p][0];
    if (t >= 0) printf("%s: %s keeps what each turn makes, because its state holds %s\n", place(r->at), w, str_of(t)); else if (!r->frees) printf("%s: %s keeps what each turn makes, because it stores a list or a ref into a pile from outside\n", place(r->at), w); } }
#ifdef __EMSCRIPTEN__
#define PROGRAM fopen(PROGRAM_FILE, "rb") /* the Makefile embeds it and what it imports */
static char *own_path(void) { return realpath(PROGRAM_FILE, NULL); }
static void turn(void) { if (!vm()) { emscripten_cancel_main_loop(); exit(0); } }
#else
#define PROGRAM program_
static FILE *program_;
/* where the file on stdin is, or NULL for a pipe or a terminal */
static char *own_path(void) { if (run_) return realpath(run_, NULL); struct stat st; char p[PATH_MAX]; if (fstat(0, &st) || !S_ISREG(st.st_mode) || !st.st_nlink) return NULL; /* zsh gives a heredoc as a file in /tmp that has no name any more */
#ifdef F_GETPATH
    if (fcntl(0, F_GETPATH, p) < 0) return NULL;
#else
    ssize_t n = readlink("/proc/self/fd/0", p, sizeof p - 1); if (n <= 0) return NULL; p[n] = 0;
#endif
    return *p == '/' ? strdup(p) : NULL; }
#endif
static void stdout_check(void) { fflush(stdout); if (out_failed()) { fprintf(stderr, "cannot write to stdout: %s\n", strerror(out_failed())); _exit(1); } }
/* ---- from the text to the code ----
   A file is planned and written at once, and a shell's line after the places before it: each of the two passes goes on from where it was. */
static struct { int cur; U used; } seen_[2]; static Fn top_fn; static int planned = 1, checked; /* the words with an effect before these are written, and checked */
static void plan_text(const char *from) { src = from; Nodes l = parse(0); int in = nscope; for (elab = 0; elab < 2; elab++) { cur = seen_[elab].cur; used = seen_[elab].used; walked = dead = 0; out = &fns[0]->ir; FOR(i, l.n) walk_node(&l.v[i]);
        if (!elab && !shell_) bodies(in); seen_[elab].cur = cur; seen_[elab].used = used; } elab = 1; fns[0]->s1 = cur; }
static void plan_user(size_t from) { no_nul(from); plan_text(text + from); }
/* A word that nothing calls is planned too, and then dropped: for what its effect says it takes, or with nothing known of the piles that it takes. One that takes a body has no plan without a call */
static void uncalled(Val *v) { Bind *b = v->b; int called = file_at(b->at) || v->reads || (!b->sig && holds(ty[b->t].a, 8)); for (int k = v->fns; k; k = fns[k]->next) called |= k < live; if (called) return; Fn g = { .v = v };
    if (b->sig) { int f = tsig(b->sig, b->sym); memset(frozen, 0, sizeof frozen); nfrozen = nregion; g = fn_of(v, top_of(ty[f].a, INT_MAX), top_of(ty[f].b, INT_MAX), 0); } add_fn(g); }
static void write_text(void) { live = 0;
    for (int i = 0; ; i = i ? i + 1 : planned) { if (i == nfns) { if (!live) live = nfns; while (i == nfns && checked < ndefs) uncalled(defs[checked++]); if (i == nfns) break; }
        Fn *f = fns[i]; instn = f->in ? i : 0; if (i) { plan_fn(f); f->frees = left(f->s1, 0) < 0; } f->calls.n = 0; settle_ir(&f->ir, f); }
    carry(); count_stacks(); while (nfns > live) { nfns--; fns[nfns]->v->fns = fns[nfns]->next; } live = 0; if (show_) { FOR(i, nfns) loops(&fns[i]->ir); printf("stacks: %d\n", fns[0]->stacks); }
    rings(); FOR(i, nfns) CALLS(r, fns[i]) { fns[r->t]->callers++; fns[i]->rings |= ring[i] == ring[r->t]; } FOR(i, nfns) CALLS(r, fns[i]) fns[r->t]->for_ring |= fns[i]->rings; FOR(i, nfns) weigh(fns[i]); write_fn(fns[0], 0); int gmx = mx, gloc = nloc; for (; planned < nfns; planned++) if (!fns[planned]->inside) write_fn(fns[planned], planned); mx = gmx; nloc = gloc; }
static void make_stacks(void) {
    size_t lb = LANE_BYTES + GUARD; top_ = calloc(LANES + 1, sizeof *top_); high_ = calloc(LANES + 1, sizeof *high_);
#ifdef __EMSCRIPTEN__
    lanes = malloc(fns[0]->stacks * lb + 8); stack = malloc(STACK_WORDS * 8); if (!lanes || !stack) err("this program needs %d stacks of %d MB, and the browser refused the memory", fns[0]->stacks, LANE_MB);
    FOR(i, fns[0]->stacks) top_[i] = high_[i] = lanes + i * lb;
#else
    lanes = mmap(NULL, LANES * lb, PROT_NONE, MAP_PRIVATE|MAP_ANON|MAP_NORESERVE, -1, 0); if (lanes == MAP_FAILED) err("can't reserve the stacks"); FOR(i, LANES) { mprotect(lanes + i * lb, LANE_BYTES, PROT_READ|PROT_WRITE); top_[i] = high_[i] = lanes + i * lb; }
    stack = mmap(NULL, STACK_WORDS * 8, PROT_READ|PROT_WRITE, MAP_PRIVATE|MAP_ANON|MAP_NORESERVE, -1, 0);
#endif
    held.cs = more(NULL, sizeof(Call) * 1000000); }
static void start(void) { held.pc = code + fns[0]->start; held.fp = stack; held.L = top_; held.nc = 0; }
#ifndef __EMSCRIPTEN__
/* ---- the shell ----
   NOTE: A fork before each line holds the state before it, and goes on when the line fails. Alternative: undo what the line did, in
   the same process. That takes a copy of the stack and a rule for each kind of thing that a line can change. What a line wrote or
   sent stays done. */
/* What a line leaves has the type it has at its end, as at the end of a program, so the next line can't change how it lies in memory */
static void settle(int t, int row) { step(); t = find(t); Ty x = ty[t]; if (!t || x.k == T_FN) return; if (open_(x)) { ty[t].to = row ? rnil : least(x); return; } settle(x.a, x.k == T_REC || x.k == T_TAG); settle(x.b, x.k == R_EXT); }
static void show_left(int s) { s = find(s); if (ty[s].k != S_EXT) return; show_left(ty[s].a); int t = find(ty[s].b), at_ = end(ty[s].a); if (is(ty[s].a, S_EXT)) putchar(' '); if (ty[t].k == T_FN) fputs("(...)", stdout); else if (ty[t].k == T_SOCK) printf("socket"); else prt(t, stack + at_, 1); }
static void show_stack(void) { if (is(seen_[1].cur, S_NIL)) fputs("(empty)", stdout); else show_left(seen_[1].cur); putchar('\n'); fflush(stdout); }
static volatile sig_atomic_t in_line; static void stopped(int s) { (void)s; if (in_line) { if (write(2, "\n-- stopped\n", 12) < 0) _exit(2); _exit(1); } }
static int shell(void) {
    /* This process only waits for the last of the others, which says how the last line went. The terminal's own shell watches this one */
    int all[2], held_[2]; char last_ = 1; if (pipe(all)) err("the shell can't start: %s", strerror(errno)); pid_t kid = fork(); if (kid < 0) err("the shell can't start: %s", strerror(errno));
    if (kid) { signal(SIGINT, SIG_IGN); signal(SIGCHLD, SIG_IGN); close(all[1]); while (read(all[0], &last_, 1) > 0) {} return last_; }
    close(all[0]); catch_faults(); last_ = 0; struct sigaction sa = {0}; sa.sa_handler = stopped; sigaction(SIGINT, &sa, NULL); shell_ = 1; write_text(); start(); vm();
    char *line = NULL; size_t cap = 0;
    for (;;) { fputs("> ", stdout); fflush(stdout); ssize_t len = getline(&line, &cap, stdin);
        if (len < 0 && errno == EINTR && !feof(stdin)) { clearerr(stdin); putchar('\n'); continue; } if (len < 0) break;
        size_t from = ntext; add_text(line, len);
        if (pipe(held_)) err("the shell can't keep what it has: %s", strerror(errno)); in_line = 1; pid_t before = fork(); if (before < 0) err("the shell can't keep what it has: %s", strerror(errno));
        if (!before) { signal(SIGINT, SIG_IGN); close(held_[1]); ssize_t got; while ((got = read(held_[0], &last_, 1)) < 0 && errno == EINTR) {} if (got) _exit(0);
            close(held_[0]); catch_faults(); in_line = 0; sigaction(SIGINT, &sa, NULL); last_ = 1; show_stack(); continue; }
        close(held_[0]); user_at = 0; int names = nscope; fns[0]->ir = (IRs){0}; fns[0]->s0 = seen_[1].cur;
        plan_user(from); if (!dead) { FOR(k, 2) settle(seen_[k].cur, 0); for (int i = names; i < nscope; i++) { Bind *b = scope[i].b; if (!b->body && !b->sig && !b->type && !b->prim) { settle(b->t, 0); if (b->val) settle(b->val->t, 0); } } }
        write_text(); start(); vm(); at_pc = NULL; show_stack();
        if (write(held_[1], "", 1) != 1) err("the shell can't go on: %s", strerror(errno)); close(held_[1]); waitpid(before, NULL, 0); in_line = 0; last_ = 0; }
    putchar('\n'); fflush(stdout); if (write(all[1], &last_, 1) != 1) err("the shell can't end: %s", strerror(errno)); return last_; }
#endif
#ifdef SLAP_PROGRAM
/* ---- a compiled program ----
   examples/compiler.slap turns a program of slap into code, and this file with -DSLAP_PROGRAM is the run time that it is linked with: the stacks, the
   words that reach outside, show, eq, packs and the errors. The code gives each of them its place in the text, and comes with what they read: the texts, the names of the
   symbols and words, the types that show and eq go by, seven ints for each, and the layouts of its packs.
   NOTE: So a program prints, fails and writes files as it does in slap. Alternative: a run time in QBE's language over libc. Each system has its own struct stat and errno, and
   sockets, TLS and the window would be there twice. */
extern const char slap_syms[], slap_words[]; extern char slap_text[]; extern const int slap_types[], slap_layouts[], slap_counts[5]; extern const struct { I from, to; char *path; } slap_files[];
void slap_main(char **L); static int *word_ids;
void slap_die(int at, const char *f, ...) { program_at = at; va_list a; va_start(a, f); stop(f, a); va_end(a); }
void slap_fail(int at, const char *s, I n, int got) { head(at); if (got) fputs("fail got ", stderr); fwrite(s, 1, n, stderr); fputc('\n', stderr); point(at); exit(1); }
void slap_sys(int at, int word, I *d, int l, char **L, int t) { program_at = at; sys(word_ids[word], d, l, L, t); }
int slap_eq(int at, int t, const I *a, const I *b) { program_at = at; return eqv(t, a, b); }
void slap_append(int at, char *to, const char *from, I n) { program_at = at; if (n + 8 > room_at(to)) full(); if (n) memcpy(to, from, n); }
/* the same for slots, of which h is the header, and n elements of z bytes */
void slap_fill(int at, I *h, const char *from, I n, I z, I most) { program_at = at; if (n > most - *h) die("push: %lld more do not fit in %lld slots that hold %lld", n, most, *h); if (n) memcpy((char *)(h + 1) + *h * z, from, n * z); *h += n; }
void slap_lanes(int at, int op, I *d, const I *p, const I *q) { I k = p[0]; program_at = at; if (k != q[0]) die("%s: expected slots that hold as many on both sides, got %lld and %lld", (const char *[]){ "add", "sub", "mul", "below" }[op & 3], k, q[0]);
#define OVER(x) for (I i = 1; i <= k; i++) d[i] = (I)(x); break
    switch (op) { case 0: OVER((U)p[i] + (U)q[i]); case 1: OVER((U)p[i] - (U)q[i]); case 2: OVER((U)p[i] * (U)q[i]); case 3: OVER(p[i] < q[i]); case 4: OVER(B(D(p[i]) + D(q[i]))); case 5: OVER(B(D(p[i]) - D(q[i]))); case 6: OVER(B(D(p[i]) * D(q[i]))); case 7: OVER(D(p[i]) < D(q[i])); } d[0] = k; }
void slap_pick(int at, I *d, const I *m, const I *q, I z) { I k = m[0]; program_at = at; if (k != d[0] || k != q[0]) die("pick: expected slots that hold as many in all three, got %lld, %lld and %lld", k, d[0], q[0]); for (I i = 0; i < k; i++) if (!m[1+i]) memcpy(d + 1 + i*z, q + 1 + i*z, z * sizeof(I)); }
I slap_pack_in(int at, int k, const I *v, char *p, char *from, int words_) { I most = 9 * (I)words_ + 8; program_at = at; if (most > GUARD && most > room_at(p)) full(); return (I)pack_in(layouts + k, v, (unsigned char *)p, (unsigned char *)from); }
I slap_pack_out(int at, int k, const char *p, I *to) { program_at = at; return (I)pack_out(layouts + k, (const unsigned char *)p, to); }
static void *run_program(void *none) { cstack = __builtin_frame_address(0); catch_faults(); slap_main(top_); return none; }
int main(int argc, char **argv) { atexit(stdout_check); signal(SIGXFSZ, SIG_IGN); gargc = argc - 1; gargv = argv + 1; run_ = argv[0]; /* so read-line may read stdin */ elab = 0;
    const char *s = slap_syms; FOR(i, slap_counts[0]) { if (sym(s) != i) { fprintf(stderr, "-- symbol %d of this program is a second %s: a bug in compiler.slap\n", i, s); return 1; } s += strlen(s) + 1; }
    word_ids = more(NULL, sizeof(int) * (slap_counts[1] + 1)); s = slap_words; FOR(i, slap_counts[1]) { int p = 1; while (words[p][0] && strcmp(words[p][0], s)) p++; word_ids[i] = p; s += strlen(s) + 1; }
    FOR(i, slap_counts[2]) { const int *e = slap_types + 7 * i; mk(e[0], e[2], e[3]); ty[i].flags = (uint8_t)e[1]; ty[i].sym = e[4]; ty[i].lvl = e[5]; ty[i].ex = e[6]; }
    layouts = more(NULL, sizeof(int) * (clayouts = slap_counts[3] + 64)); memcpy(layouts, slap_layouts, sizeof(int) * (nlayouts = slap_counts[3]));
    nfiles = slap_counts[4]; files = calloc(nfiles, sizeof *files); text = slap_text; FOR(i, nfiles) { files[i].from = (int)slap_files[i].from; files[i].to = (int)slap_files[i].to; files[i].path = slap_files[i].path; ntext = slap_files[i].to; }
    make_stacks();
#ifdef __APPLE__
    run_program(NULL); /* the linker makes the stack of the first thread large, and a window needs that thread */
#else
    pthread_attr_t a; pthread_t t; int er = pthread_attr_init(&a) || pthread_attr_setstacksize(&a, CSTACK + CGUARD) || pthread_attr_setguardsize(&a, CGUARD) || pthread_create(&t, &a, run_program, NULL) || pthread_join(t, NULL); if (er) { fputs("-- no room for the stack of this program\n", stderr); return 1; }
#endif
    return 0; }
#else
int main(int argc, char **argv) {
    atexit(stdout_check);
#ifndef __EMSCRIPTEN__
    cstack = __builtin_frame_address(0); catch_faults();
    signal(SIGXFSZ, SIG_IGN); /* a write past a file size limit then fails, and write says so */
#endif
#ifdef SLAP_SDL
    windows = 1;
#endif
    /* a flag stands before the program's own arguments, which may start with -- too */
    int a = 1, check = 0; for (; a < argc && !strncmp(argv[a], "--", 2); a++) { if (!strcmp(argv[a], "--show")) show_ = 1; else if (!strcmp(argv[a], "--headless")) headless = windows = 1; else if (!strcmp(argv[a], "--check")) check = windows = 1; else if (!strcmp(argv[a], "--profile")) profile = 1;
#ifndef __EMSCRIPTEN__
        /* the last flag: what follows the file is for the program, and so is stdin */
        else if (!strcmp(argv[a], "--run") && a + 1 < argc) { run_ = argv[a + 1]; a += 2; break; }
#endif
        else { fprintf(stderr, "unknown flag: %s\nusage: slap [--check] [--headless] [--profile] [--show] [args...] < file.slap\n       slap [--check] [--headless] [--profile] [--show] --run file.slap [args...]\n", argv[a]); return 1; } } gargc = argc - a; gargv = argv + a;
    sym(""); mk(R_NIL, 0, 0); tint = mk(T_INT, 0, 0); tbool = mk(T_BOOL, 0, 0); tflt = mk(T_FLT, 0, 0); tsym = mk(T_SYM, 0, 0); tbyte = mk(T_BYTE, 0, 0); tsock = mk(T_SOCK, 0, 0); tlisten = mk(T_SOCK, 0, 0); ty[tlisten].sym = 1; snil = mk(S_NIL, 0, 0); rnil = mk(R_NIL, 0, 0); tunit = mk(T_REC, rnil, 0);
#ifndef __EMSCRIPTEN__
    if (!run_) program_ = stdin; else if (!(program_ = fopen(run_, "rb"))) { fprintf(stderr, "--run: %s: %s\n", run_, strerror(errno)); return 1; }
    int by_line = !run_ && isatty(0) && !check; if (by_line && profile) { fputs("--profile expects a program on stdin, and this is a terminal. Run slap --profile < file.slap\n", stderr); return 1; } if (by_line && !headless) windows = 0;
#endif
    fns = more(NULL, sizeof *fns); fns[0] = &top_fn; nfns = 1; top_fn.s0 = seen_[0].cur = seen_[1].cur = snil; files = calloc(1, sizeof *files); nfiles = 1;
    read_types(); /* the words of the language, and then those of the platforms, which a file asks for */
    FOR(k, 2) { for (int p = 1; words[p][0]; p++) if (!platform_of(words[p][0]) == !k) { Bind *b = calloc(1, sizeof *b); b->sym = sym(words[p][0]); b->prelude = 1; b->prim = p; enter(b, 1); } plan_text(k ? PLATFORM_WORDS : PRELUDE); if (!k) nfile = nscope; }
    for (int i = nfile; i < nscope; i++) { GROW(world, nworld, cworld); world[nworld++] = scope[i].b; } leave(nfile); prelude_on = 0; files[0].open = 1; files[0].path = own_path();
#ifndef __EMSCRIPTEN__
    if (by_line) { make_stacks(); return shell(); }
#endif
    add_text("", 0); { FILE *f = PROGRAM; slurp(f, "the program"); if (f != stdin) fclose(f); } plan_user(0); still_open(0, "the program"); for (int s = find(cur); ty[s].k == S_EXT; s = find(ty[s].a)) if (holds(ty[s].b, 4)) err("the program ends with a socket still open. End it with close"); write_text();
    if (show_) { for (int i = 1; i < nfiles; i++) printf("imports %s\n", shown_path(i)); for (int p = 1; platforms[p][0]; p++) FOR(i, nfiles) if (files[i].given >> p & 1) printf("'%s is given to %s\n", platforms[p][0], i ? shown_path(i) : "the program"); }
    if (check) { fprintf(stderr, "type check passed\n"); return 0; }
    make_stacks(); if (profile) start_profile();
    start();
#ifdef __EMSCRIPTEN__
    if (vm()) emscripten_set_main_loop(turn, 0, 1);
#else
    vm();
#endif
    if (show_) FOR(i, fns[0]->stacks) printf("stack %d held at most %zu bytes\n", i, ((high_[i] > top_[i] ? high_[i] : top_[i]) - (lanes + i * (LANE_BYTES + GUARD))));
    return 0; }
#endif
