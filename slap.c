/* slap: a stack language on Goose's stacks (aardappel.github.io/goose). A pile only grows, so a ref
   into it stays good. A stack grows and shrinks, so nothing points into it. Slots lie inside the
   value. build finishes a pile or a stack into a list, which is read-only and shared by address.
   Read, then two passes over the same walk: the first infers each word's general type, the second
   writes every word out at its call with concrete types, so sizes, stacks and releases are all
   fixed before the program runs. A value is 8-byte words with no tag. */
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
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <sys/stat.h>
#include <dirent.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/wait.h>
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
typedef int64_t I;
typedef uint64_t U;

/* ---- symbols and errors ---- */
static char **syms;
static int nsyms, csyms;
static int sym(const char *s) {
    static int first[4096],
        *next; /* the symbols of one hash, the last made first, each as its number plus one */
    unsigned h = 0;
    for (const char *p = s; *p; p++) h = h * 31 + (unsigned char)*p;
    h %= 4096;
    for (int i = first[h]; i; i = next[i - 1])
        if (!strcmp(syms[i - 1], s)) return i - 1;
    if (nsyms == csyms) {
        csyms = csyms ? 2 * csyms : 256;
        syms = realloc(syms, (size_t)csyms * sizeof *syms);
        next = realloc(next, (size_t)csyms * sizeof *next);
    }
    next[nsyms] = first[h];
    syms[nsyms] = strdup(s);
    return first[h] = ++nsyms, nsyms - 1;
}
static int prelude_on = 1, later; /* later: in the second walk of this many loops */
static int delim(int c) { return !c || strchr(" \t\r\n()[]{}\"", c); }
/* A place in the user's text is its offset and 1, and 0 is a place in the prelude */
static char *text;
static size_t ntext;
static int user_at;
/* Each file's text lies in text, from one offset to another. The first file is the program, and in
 * the shell its lines lie around the others */
typedef struct File File;
static File *files;
static int nfiles;
static int file_at(int at);
static const char *place(int at);
static void head(int at) {
    fflush(stdout);
    fputs("-- ", stderr);
    if (at) fprintf(stderr, "%s: ", place(at));
}
/* the line that a place lies on, 100 bytes of it on each side, and a mark under its word */
static const char *nul; /* a NUL byte that the program holds. Any other one ends a file */
static void point(int at) {
    if (!at) return;
    const char *s = text + at - 1, *a = s, *w = s + 1, *z = s, *e = text + ntext;
    while (a > text && a[-1] && a[-1] != '\n' && s - a < 100) a--;
    while (z < e && (*z || z == nul) && *z != '\n' && z - s < 100) z++;
    while (w < z && !delim(*s) && !delim(*w)) w++;
#define INSIDE(c) (((c) & 192) == 128) /* a byte inside a character */
    while (INSIDE(*a)) a++;
    while (z < e && INSIDE(*z)) z--;
    fputs("\n    ", stderr);
    fwrite(a, 1, (size_t)(z - a), stderr);
    fputs("\n    ", stderr);
    for (; a < w; a++)
        if (!INSIDE(*a)) fputc(a >= s ? '^' : *a == '\t' ? '\t' : ' ', stderr);
    fputc('\n', stderr);
}
static void err(const char *f, ...) {
    va_list a;
    va_start(a, f);
    head(user_at);
    vfprintf(stderr, f, a);
    if (later)
        fputs("\n   The first turn of the loop is fine. A later turn may meet this, when the piles "
              "and names of the first are gone",
            stderr);
    fputc('\n', stderr);
    va_end(a);
    point(user_at);
    exit(1);
}

/* ---- reading ---- */
enum {
    N_INT,
    N_FLT,
    N_STR,
    N_SYM,
    N_WORD,
    N_BODY,
    N_LIST,
    N_REC,
    N_LET,
    N_DEF,
    N_AT,
    N_EDIT,
    N_SET,
    N_WITH,
    N_TAG,
    N_CASE,
    N_SIG,
    N_TYPE,
    N_SLOTS,
    N_IMPORT
};
typedef struct Node Node;
typedef struct {
    Node *v;
    int n, c;
} Nodes;
struct Node {
    int k, at, sym, prelude, learned;
    I i;
    char *w;
    Nodes x, y;
};
static Node *addn(Nodes *l, Node n) {
    if (l->n == l->c) l->v = realloc(l->v, (size_t)(l->c = l->c ? 2 * l->c : 8) * sizeof *l->v);
    l->v[l->n] = n;
    return &l->v[l->n++];
}
static const char *src;
/* path is NULL for a program that is no file. env is each pass's names at the file's end, over
 * those of the language */
struct File {
    int from, to, open, walked[2];
    char *path;
    Nodes nodes;
    struct Bind *env[2];
};
static int file_at(int at) {
    for (int f = 1; f < nfiles; f++)
        if (files[f].from < at && at <= files[f].to + 1) return f;
    return 0;
}
static const char *shown_path(int f) {
    static char here[PATH_MAX];
    size_t n = getcwd(here, sizeof here) ? strlen(here) : 0;
    const char *p = files[f].path;
    return n > 1 && !strncmp(p, here, n) && p[n] == '/' ? p + n + 1 : p;
}
static const char *place(int at) {
    static char two[2][PATH_MAX + 32];
    static int turn;
    char *b = two[turn ^= 1];
    int f = file_at(at), n = 1;
    for (int i = f ? files[f].from : 0; i < at - 1; i++)
        n += text[i] == '\n' && (f || !file_at(i + 1));
    if (f) snprintf(b, sizeof *two, "%s, line %d", shown_path(f), n);
    else snprintf(b, sizeof *two, "line %d", n);
    return b;
}
/* The file of examples/lib that defines w outside of all brackets, or NULL. NOTE: It reads the
   files when a word is unknown. Alternative: an index that make writes. It costs a build step, and
   a file that goes stale. */
static const char *library_of(const char *w) {
    static char name[256], body[1 << 20];
    char want[2][140];
    snprintf(want[0], sizeof want[0], "'%s let", w);
    snprintf(want[1], sizeof want[1], "=%s", w);
    DIR *d = opendir("examples/lib");
    if (!d) return NULL;
    int hit = 0;
    for (struct dirent *e; !hit && (e = readdir(d));) {
        char path[300];
        snprintf(path, sizeof path, "examples/lib/%s", e->d_name);
        size_t n = strlen(path);
        if (strcmp(path + n - 5, ".slap")) continue;
        FILE *f = fopen(path, "rb");
        if (!f) continue;
        body[fread(body, 1, sizeof body - 1, f)] = 0;
        fclose(f);
        int in = 0;
        for (const char *p = body; *p && !hit; p++) {
            if (*p == '"') {
                while (*++p && *p != '"') p += *p == '\\' && p[1];
                if (!*p) break;
            } else if (p[0] == '-' && p[1] == '-') {
                p += strcspn(p, "\n");
                if (!*p) break;
            } else if (strchr("([{", *p)) in++;
            else if (strchr(")]}", *p)) in--;
            else if (!in && (p == body || delim(p[-1])))
                for (int i = 0; i < 2; i++) {
                    size_t k = strlen(want[i]);
                    hit |= !strncmp(p, want[i], k) && delim(p[k]);
                }
        }
        snprintf(name, sizeof name, "%s", e->d_name);
    }
    closedir(d);
    return hit ? name : NULL;
}
static int depth, text_float(const char *s, I n, char *to, double *d);
static int says(Nodes *l, int s) {
    for (int i = 0; i < l->n; i++)
        if ((l->v[i].k == N_WORD && l->v[i].sym == s) || says(&l->v[i].x, s)) return 1;
    return 0;
}
static int import(const char *rel);
static int is_prim(int s);
/* The ifs inside ifs of (test) (body) ... (else), and n is the word if */
static void chain(Nodes *l, Nodes q, Node n) {
    Node els = q.v[q.n - 1], ap = n;
    ap.sym = sym("apply");
    for (int i = q.n - 3;; i -= 2) {
        Nodes o = {0}, *to = i ? &o : l;
        ap.at = q.v[i].at;
        addn(to, q.v[i]);
        addn(to, ap);
        addn(to, q.v[i + 1]);
        addn(to, els);
        addn(to, n);
        if (!i) break;
        els.x = o;
        els.y = (Nodes){0};
        els.at = q.v[i].at;
    }
}
static Nodes parse(int close) {
    Nodes l = {0};
    int from = user_at;
    if (++depth > 1000) err("brackets nested more than 1000 deep");
    for (;;) {
        while (*src && strchr(" \t\r\n", *src)) src++;
        if (src[0] == '-' && src[1] == '-') {
            while (*src && *src != '\n') src++;
            continue;
        }
        if (!prelude_on) user_at = (int)(src - text) + 1;
        if (!*src) {
            if (close) {
                user_at = from;
                err("the text ends before the closing %c of this", close);
            }
            depth--;
            return l;
        }
        if (!strncmp(src, "\xef\xbb\xbf", 3))
            err("a byte order mark: three bytes that some editors put at the start of a file. Save "
                "the file as UTF-8 without it");
        Node n = {.at = user_at, .prelude = prelude_on};
        char c = *src;
        if (c == close) {
            src++;
            depth--;
            return l;
        }
        if (strchr(")]}", c)) err("a stray %c", c);
        if (c == '(' || c == '[' || c == '{') {
            src++;
            n.k = c == '(' ? N_BODY : c == '[' ? N_LIST : N_REC;
            n.x = parse(c == '(' ? ')' : c == '[' ? ']' : '}');
            addn(&l, n);
            continue;
        }
        if (c == '"') {
            int cap = 16;
            n.k = N_STR;
            n.w = malloc(16);
            for (src++; *src != '"'; src++) {
                int b = (unsigned char)*src;
                if (!b) err("the text ends inside a string");
                if (b == '\\') {
                    b = *++src;
                    b = b == 'n'                ? 10
                        : b == 't'              ? 9
                        : b == 'r'              ? 13
                        : b == '\\' || b == '"' ? b
                                                : -1;
                    if (b < 0) err("a string has an unknown escape");
                }
                if (n.i == cap) n.w = realloc(n.w, (size_t)(cap *= 2));
                n.w[n.i++] = (char)b;
            }
            src++;
            addn(&l, n);
            continue;
        }
        char b[128];
        int m = 0;
        while (!delim(*src)) {
            if (m == 127) err("a word longer than 127 characters");
            b[m++] = *src++;
        }
        b[m] = 0;
        char *e;
        errno = 0;
        long long iv = strtoll(b, &e, 10);
        if ((b[0] >= '0' && b[0] <= '9') || (b[0] == '-' && b[1] >= '0' && b[1] <= '9')) {
            if (!*e) {
                if (errno) err("%s does not fit in 64 bits", b);
                n.k = N_INT;
                n.i = iv;
            } else {
                double d;
                char to[128];
                if (!text_float(b, (I)strlen(b), to, &d))
                    err("'%s' is not a number, or lies outside of what a float holds", b);
                n.k = N_FLT;
                memcpy(&n.i, &d, 8);
            }
            addn(&l, n);
            continue;
        }
        if (b[0] == '\'') {
            n.k = N_SYM;
            n.sym = sym(b + 1);
            addn(&l, n);
            continue;
        }
        if (b[0] == '.' && b[1] && !(b[1] >= '0' && b[1] <= '9')) {
            n.k = N_AT;
            n.sym = sym(b + 1);
            addn(&l, n);
            continue;
        } /* .x is 'x at */
        /* =x is 'x let, and #x is 'x tag */
        if ((b[0] == '=' || b[0] == '#') && b[1] && b[1] != b[0]) {
            Node y = n;
            y.k = N_SYM;
            y.sym = sym(b + 1);
            addn(&l, y);
            strcpy(b, b[0] == '=' ? "let" : "tag");
        }
        n.k = N_WORD;
        n.sym = sym(b);
        Node *p = l.n ? &l.v[l.n - 1] : NULL;
        int k = !strcmp(b, "let")    ? N_LET
                : !strcmp(b, "at")   ? N_AT
                : !strcmp(b, "edit") ? N_EDIT
                : !strcmp(b, "set")  ? N_SET
                : !strcmp(b, "with") ? N_WITH
                : !strcmp(b, "tag")  ? N_TAG
                                     : -1;
        /* without a 'name right before it, sym is -1, and the word takes the name from the stack */
        if (k >= 0) {
            n.k = k;
            n.sym = -1;
            if (p && p->k == N_SYM) {
                n.sym = p->sym;
                l.n--;
            }
            if (k == N_LET && n.sym >= 0 && l.n && l.v[l.n - 1].k == N_BODY) {
                n.k = N_DEF;
                Node q = l.v[--l.n];
                n.x = q.x;
                n.y = q.y;
                /* a word that calls itself is known by its effect while its body is read */
                if (n.y.n && says(&n.x, n.sym)) {
                    Node g = n;
                    g.k = N_SIG;
                    g.x = n.y.v[0].x;
                    g.y = n.y.v[1].x;
                    n.y = (Nodes){0};
                    addn(&l, g);
                }
            }
        } else if (!strcmp(b, "case") && p && p->k == N_REC && p->x.n &&
                   (p->x.v[0].k == N_INT || p->x.v[0].k == N_STR || p->x.v[0].k == N_FLT)) {
            /* x {1 (A) 2 (B) '_ (C)} case is x =v {(v 1 eq) (A) (v 2 eq) (B) (C)} if, with a name
             * that no program can write */
            Nodes q = p->x, to = {0};
            int last = q.n - 2, kind = q.v[0].k;
            static int ncases;
            char v[32];
            if (q.n % 2 || q.v[last].k != N_SYM || strcmp(syms[q.v[last].sym], "_"))
                err("case by a value takes pairs of a number or a text and a (body), then '_ and a "
                    "(body) for the rest");
            if (kind == N_FLT) err("case takes tags, ints or texts. Compare floats with if");
            /* each clause is an if inside the one before it, and the C stack ends somewhat later */
            if (last / 2 > 200)
                err("case by a value takes 200 values at most, and this one has %d. Look the value "
                    "up "
                    "in a list instead",
                    last / 2);
            snprintf(v, sizeof v, "case's value %d", ncases++);
            Node let = n, name = n, eq = n;
            let.k = N_LET;
            let.w = "case";
            let.sym = name.sym = sym(v);
            eq.sym = sym("eq");
            *p = let;
            for (int i = 0; i <= last; i += 2) {
                Node *lit = &q.v[i];
                if (q.v[i + 1].k != N_BODY)
                    err("case by a value takes pairs of a number or a text and a (body), then '_ "
                        "and a (body) for the rest");
                if (i == last) {
                    addn(&to, q.v[i + 1]);
                    break;
                }
                if (lit->k != kind)
                    err("case by a value takes numbers alone or texts alone, and this one has both "
                        "or something else");
                for (int j = 0; j < i; j += 2)
                    if (q.v[j].i == lit->i &&
                        (kind == N_INT || !memcmp(q.v[j].w, lit->w, (size_t)lit->i))) {
                        user_at = lit->at;
                        err("case has this value twice");
                    }
                Node test = n;
                test.k = N_BODY;
                test.at = name.at = eq.at = lit->at;
                addn(&test.x, name);
                addn(&test.x, *lit);
                addn(&test.x, eq);
                addn(&to, test);
                addn(&to, q.v[i + 1]);
            }
            n.sym = sym("if");
            chain(&l, to, n);
            continue;
        } else if (!strcmp(b, "case")) {
            if (!p || p->k != N_REC) err("%s needs its {'name (body) ...} right before it", b);
            n.k = N_CASE;
            n.x = p->x;
            l.n--;
            if (!n.x.n || n.x.n % 2) err("case takes pairs of a 'tag and a (body)");
            for (int i = 0; i < n.x.n; i += 2)
                if (n.x.v[i].k != N_SYM || n.x.v[i + 1].k != N_BODY)
                    err("case takes pairs of a 'tag and a (body)");
        } else if (!strcmp(b, "import")) {
            if (!p || p->k != N_STR)
                err("import needs a written path right before it, as in: \"./nodes.slap\" import");
            if (close) err("import stands outside of all brackets");
            if (memchr(p->w, 0, (size_t)p->i) || p->i >= PATH_MAX) err("this can't be a path");
            char path[PATH_MAX];
            snprintf(path, sizeof path, "%.*s", (int)p->i, p->w);
            l.n--;
            n.k = N_IMPORT;
            n.i = import(path);
        } else if (!strcmp(b, "slots")) {
            if (!p || p->k != N_INT || p->i < 0 || p->i > 4096)
                err("slots needs a written number right before it, 0 to 4096, as in: 4 slots. How "
                    "many is part of the type");
            n.k = N_SLOTS;
            n.i = p->i;
            l.n--;
        } else if (!strcmp(b, "effect") && l.n > 2 && p->k == N_BODY && p[-1].k == N_LIST &&
                   p[-2].k == N_LIST) {
            n = *p;
            n.y = (Nodes){0};
            addn(&n.y, p[-2]);
            addn(&n.y, p[-1]);
            l.n -= 3;
        } else if (!strcmp(b, "effect")) {
            if (l.n < 3 || p->k != N_LIST || p[-1].k != N_LIST || p[-2].k != N_SYM)
                err("effect needs [takes] [gives] (body) before it, as in: [int int] [int] (mul) "
                    "effect 'area let. For two words that call each other it takes 'name [takes] "
                    "[gives], and the body follows later");
            n.k = N_SIG;
            n.sym = p[-2].sym;
            n.x = p[-1].x;
            n.y = p->x;
            l.n -= 3;
        } else if (!strcmp(b, "type")) {
            if (l.n < 2 || p->k != N_LIST || p[-1].k != N_SYM)
                err("type needs 'name [what it stands for] before it");
            n.k = N_TYPE;
            n.sym = p[-1].sym;
            n.x = p->x;
            l.n -= 2;
        } else if (!strcmp(b, "if") && p && p->k == N_REC && p->x.n &&
                   p->x.v[0].k == N_BODY) { /* {(test) (body) ... (else)} if is ifs inside ifs */
            Nodes q = p->x;
            l.n--;
            if (q.n < 3 || q.n % 2 == 0)
                err("if takes pairs of a (test) and a (body), then an (else)");
            for (int i = 0; i < q.n; i++)
                if (q.v[i].k != N_BODY)
                    err("if takes pairs of a (test) and a (body), then an (else)");
            chain(&l, q, n);
            continue;
        } else if (!strcmp(b, "ask")) { /* (f) 'x ask is (f swap) 'x edit swap */
            if (l.n < 2 || (p->k != N_SYM && (p->k != N_WORD || is_prim(p->sym))) ||
                p[-1].k != N_BODY)
                err("ask needs its (body) and a 'name right before it, as in: r (count) 'xs ask");
            Node e = n, q = n;
            if (p[-1].y.n) { /* its effect is of f alone */
                Node f = p[-1];
                p[-1].x = p[-1].y = (Nodes){0};
                addn(&p[-1].x, f);
                q.sym = sym("apply");
                addn(&p[-1].x, q);
            }
            q.sym = sym("swap");
            addn(&p[-1].x, q);
            e.k = N_EDIT;
            e.sym = -1;
            if (p->k == N_SYM) {
                e.sym = p->sym;
                l.n--;
            }
            e.w = "ask";
            addn(&l, e);
            n = q;
        } else if (!strcmp(b,
                       "of")) { /* 'x of is (dup) 'x edit swap, and k of is (dup) swap edit swap */
            if (!p) err("of needs a 'name before it");
            int y = p->k == N_SYM ? p->sym : -1;
            Node d = n, e = n, w = n;
            d.k = N_BODY;
            w.sym = sym("dup");
            addn(&d.x, w);
            w.sym = sym("swap");
            if (y >= 0) l.n--;
            addn(&l, d);
            if (y < 0) addn(&l, w);
            e.k = N_EDIT;
            e.sym = y;
            e.w = "of";
            addn(&l, e);
            n = w;
        }
        addn(&l, n);
    }
}

static void add_text(const char *s, size_t n) {
    text = realloc(text, ntext + n + 1);
    memcpy(text + ntext, s, n);
    text[ntext += n] = 0;
}
/* NOTE: 16 MiB at most. Alternative: read to the end. A program that never ends would fill the disk
 * with swap. */
static void slurp(FILE *f, const char *what) {
    char b[65536];
    size_t n;
    while ((n = fread(b, 1, sizeof b, f)) > 0) {
        add_text(b, n);
        if (ntext > 16 << 20)
            err("the program is longer than 16 MiB. Data comes from read, not from the program's "
                "text");
    }
    if (ferror(f)) err("can't read %s: %s", what, strerror(errno));
}
static void no_nul(size_t from) {
    nul = memchr(text + from, 0, ntext - from);
    if (nul) {
        user_at = (int)(nul - text) + 1;
        err("the program holds a NUL byte");
    }
}
/* A path starts from the directory of the file that says it. What is no file, such as a pipe or a
   terminal, says it from the working directory. NOTE: A file is known by where it really is, so it
   is read once, whichever paths lead there. Alternative: by the path as written. Two links to one
   file would then define each of its words twice. */
static int import(const char *rel) {
    static int open;
    char dir[PATH_MAX] = ".", full[2 * PATH_MAX], real[PATH_MAX];
    if (strncmp(rel, "./", 2) && strncmp(rel, "../", 3))
        err("import takes a path that starts with ./ or ../, from the directory of this file, and "
            "this is \"%s\"",
            rel);
    int by = file_at(user_at), at = user_at, d = depth;
    if (files[by].path) {
        snprintf(dir, sizeof dir, "%s", files[by].path);
        *strrchr(dir, '/') = 0;
    }
    snprintf(full, sizeof full, "%s/%s", dir, rel);
    FILE *f = realpath(full, real) ? fopen(real, "rb") : NULL;
    if (!f) err("can't import \"%s\" from %s: %s", rel, *dir ? dir : "/", strerror(errno));
    for (int i = 0; i < nfiles; i++)
        if (files[i].path && !strcmp(files[i].path, real)) {
            if (files[i].open)
                err("\"%s\" is a file that leads here by its own imports, so neither can be first. "
                    "Move what both need to a third file",
                    rel);
            fclose(f);
            return i;
        }
    if (open == 100) err("imports that lead to imports, more than 100 deep");
    size_t back = (size_t)(src - text);
    add_text("", 1);
    files = realloc(files, (size_t)(nfiles + 1) * sizeof *files);
    int me = nfiles++;
    files[me] = (File){.from = (int)ntext, .to = INT_MAX - 1, .open = 1, .path = strdup(real)};
    slurp(f, rel);
    fclose(f);
    files[me].to = (int)ntext;
    no_nul((size_t)files[me].from);
    add_text("", 1);
    src = text + files[me].from;
    depth = 0;
    open++;
    Nodes l = parse(0);
    open--;
    files[me].nodes = l;
    files[me].open = 0;
    depth = d;
    src = text + back;
    user_at = at;
    return me;
}

/* ---- types ----
   A container is T_SEQ. Its b says which: ID_DONE for a list, ID_FIX for slots, and for a pile or a
   stack the identity it got when made. So count and peek take them all, and a body cannot hand back
   some other pile. A T_REF's b is the identity of what it points into. A type that names itself has
   as its b the identity that the refs in it point into, and 0 when it has none. build marks the
   identity BUILT, which then is ID_DONE. */
enum {
    T_VAR,
    T_INT,
    T_BOOL,
    T_FLT,
    T_SYM,
    T_BYTE,
    T_SOCK,
    T_SEQ,
    T_REC,
    T_TAG,
    T_FN,
    T_REF,
    T_RIGID,
    R_EXT,
    R_NIL,
    S_EXT,
    S_NIL,
    ID_DONE,
    ID_PILE,
    ID_SIG,
    ID_FIX
};
enum {
    NOPILE = 1,
    NOFN = 2,
    NOLIST = 4,
    NOGROW = 8,
    NOSTACK = 16,
    NOSLOTS = 32,
    NOEACH = 64,
    STORES = 128,
    NUM = 256
}; /* what a type may not become; all but the first two and the last are for a container's b.
      STORES: a store goes through it. NUM: anything but an int or a float */
enum {
    VIEWED = 1,
    CHANGED = 2,
    STACK = 4,
    BUILT = 8,
    MIXED = 16,
    STORED = 32
}; /* what is known of an ID_PILE or ID_SIG, in sym */
#define GEN 1000000
typedef struct Bind Bind;
/* shut: nothing in the type can still change, so adjust need not walk it again, nor restrict_ for
 * the flags in passed */
typedef struct {
    uint8_t k, shut;
    uint16_t flags, passed;
    int lvl, a, b, sym, to, def;
    Nodes *body;
    Bind *env;
    int sz;
} Ty;
static Ty *ty;
static int nty, cty;
static int lvl, elab, serial;
/* NOTE: Compiling takes at most a million words in a pass, once each word is written out at its
   calls, eight million types, which are 448 MB of the 700 that a compile can take in all, and a
   hundred million steps from type to type, about a second. The largest program here needs a tenth,
   a fifth and a fiftieth of them. Alternative: no limit. Thirty words that each call the one before
   twice then take all of the memory, and thirty records that each hold the one before twice take
   minutes. */
#define WORDS_MAX 1000000
#define TYPES_MAX (1 << 23)
#define STEPS_MAX 100000000
static void too_long(int max, const char *what) {
    err("the program is too long to compile: it takes more than %d %s, once each word is written "
        "out at its calls. If a word calls another twice, and that one too, the length doubles "
        "each time: give one of them an effect, 'name [takes] [gives] effect, so that it is "
        "compiled once. If a record holds another twice, and that one too, its size doubles: keep "
        "them in a pile. If the program holds a long list, read it from a file",
        max, what);
}
static void step(void) {
    static int steps;
    if (++steps > STEPS_MAX) too_long(STEPS_MAX, "steps over its types");
}
static int mk(int k, int a, int b) {
    if (nty == TYPES_MAX) too_long(TYPES_MAX, "types");
    if (nty == cty) {
        ty = realloc(ty, (size_t)(cty = cty ? 2 * cty : 4096) * sizeof *ty);
        if (!ty) err("out of memory for types");
    }
    ty[nty] = (Ty){.k = (uint8_t)k, .a = a, .b = b, .to = -1, .lvl = lvl, .sz = -1};
    return nty++;
}
/* a: its age, the serial when it was made, or that of the oldest variable that took it in. b: the
 * serial when it was made */
static int var(void) {
    serial++;
    return mk(T_VAR, serial, serial);
}
static int var_f(int f) {
    int v = var();
    ty[v].flags = (uint16_t)f;
    return v;
}
/* Shortens the chain of links on its way, since each row of a list can add one. */
static int find(int t) {
    for (int u; (u = ty[t].to) >= 0; t = u)
        if (ty[u].to >= 0) ty[t].to = u = ty[u].to;
    return t;
}
static int tint, tbool, tflt, tsym, tbyte, tsock, tlisten, snil, rnil, done, tunit;
static int seq(int e, int id) { return mk(T_SEQ, e, id); }
static int tstr(void) { return seq(tbyte, done); }
static int is_text(int t) {
    Ty x = ty[find(t)];
    return x.k == T_SEQ && ty[find(x.b)].k == ID_DONE && ty[find(x.a)].k == T_BYTE;
}
static int rext(int s, int t, int r) {
    int x = mk(R_EXT, t, r);
    ty[x].sym = s;
    return x;
}

static int shown[64], nshown;
static char sbuf[8][4096];
static int sbi;
static void put(char *o, const char *s) {
    size_t n = strlen(o);
    if (n + strlen(s) + 1 < 4096) strcpy(o + n, s);
}
static void show(char *o, int t);
static void showvar(char *o, int t) {
    int i = 0;
    while (i < nshown && shown[i] != t) i++;
    if (i == nshown && nshown < 64) shown[nshown++] = t;
    char b[8];
    snprintf(b, 8, i < 26 ? "'%c" : "'%c2", 'a' + i % 26);
    put(o, b);
}
/* The fields are in the order in which a record prints: by name */
static void showrow(char *o, int r) {
    int e[256], n = 0;
    for (r = find(r); ty[r].k == R_EXT && n < 256; r = find(ty[r].b)) {
        int i = n++;
        for (; i && strcmp(syms[ty[e[i - 1]].sym], syms[ty[r].sym]) > 0; i--) e[i] = e[i - 1];
        e[i] = r;
    }
    put(o, "{");
    for (int i = 0; i < n; i++) {
        if (i) put(o, " ");
        put(o, "'");
        put(o, syms[ty[e[i]].sym]);
        put(o, " ");
        show(o, ty[e[i]].a);
    }
    if (ty[r].k == T_VAR || ty[r].k == T_RIGID) {
        if (n) put(o, " ");
        show(o, r);
    }
    put(o, "}");
}
static int hide_rest;
static int rest_of(int s) {
    for (s = find(s); ty[s].k == S_EXT;) s = find(ty[s].a);
    return s;
}
static int lone(int t) {
    int r = find(ty[find(t)].a);
    return ty[r].k == R_EXT && ty[find(ty[r].b)].k != R_EXT;
}
static int same_rest(int a, int b) { return rest_of(a) == rest_of(b); }
static void showstack(char *o, int s) {
    int hr = hide_rest;
    hide_rest = 0;
    int c[256], n = 0;
    for (s = find(s); ty[s].k == S_EXT && n < 256; s = find(ty[s].a)) c[n++] = ty[s].b;
    put(o, "[");
    if (ty[s].k == T_VAR && !hr) {
        showvar(o, s);
        if (n) put(o, " ");
    }
    while (n--) {
        show(o, c[n]);
        if (n) put(o, " ");
    }
    put(o, "]");
    hide_rest = hr;
}
static int own(int t) { return (ty[t].k == T_REC || ty[t].k == T_TAG) && ty[t].sym; }
/* whether v lies in t, bodies included */
static int leads(int t, int v) {
    t = find(t);
    Ty x = ty[t];
    if (t == v) return 1;
    if (own(t)) return 0;
    int two = x.k == T_SEQ || x.k == T_FN || x.k == R_EXT || x.k == S_EXT;
    return (two || x.k == T_REC || x.k == T_TAG || x.k == T_REF) &&
           (leads(x.a, v) || (two && leads(x.b, v)));
}
static void showid(char *o, int id) {
    Ty x = ty[id];
    int f = x.flags, st = x.sym & STACK;
    if (x.k == ID_FIX) {
        char z[32];
        snprintf(z, 32, " %d slots", x.a);
        put(o, z);
        return;
    }
    if (x.k != T_VAR && x.k != T_RIGID) {
        put(o, x.k == ID_DONE ? " list" : st ? " stack" : " pile");
        return;
    }
    if (!f) {
        put(o, " container");
        return;
    }
    const char *sep = " ";
    int can[4] = {!(f & NOLIST), !(f & (NOPILE | NOEACH | NOGROW)),
        !(f & (NOPILE | NOEACH | NOSTACK)), !(f & NOSLOTS)};
    for (int i = 0; i < 4; i++)
        if (can[i]) {
            put(o, sep);
            put(o, (const char *[]){"list", "pile", "stack", "slots"}[i]);
            sep = "-or-";
        }
}
static void show(char *o, int t) {
    if (strlen(o) > 4000) {
        put(o, "...");
        return;
    }
    t = find(t);
    Ty x = ty[t];
    if (own(t)) {
        put(o, syms[x.sym]);
        return;
    }
    switch (x.k) {
    case T_INT: put(o, "int"); break;
    case T_BOOL: put(o, "bool"); break;
    case T_FLT: put(o, "float"); break;
    case T_SYM: put(o, "sym"); break;
    case T_BYTE: put(o, "byte"); break;
    case T_SOCK: put(o, x.a ? "listener" : "socket"); break;
    case T_SEQ: {
        int id = ty[find(x.b)].k;
        int e = find(x.a);
        if (ty[e].k == T_BYTE && id == ID_DONE) {
            put(o, "str");
            break;
        }
        show(o, e);
        showid(o, find(x.b));
        break;
    }
    case T_REC: showrow(o, x.a); break;
    case T_TAG:
        showrow(o, x.a);
        put(o, " either");
        break;
    case T_FN:
        if (elab) put(o, "a body");
        else {
            int hr = hide_rest;
            put(o, "(");
            hide_rest = same_rest(x.a, x.b);
            showstack(o, x.a);
            put(o, " ");
            hide_rest = same_rest(x.a, x.b);
            showstack(o, x.b);
            put(o, ")");
            hide_rest = hr;
        }
        break;
    case T_REF:
        show(o, x.a);
        put(o, " ref");
        break;
    case T_RIGID:
        if (!(x.flags & NUM)) put(o, "'");
        put(o, syms[x.sym]);
        break;
    default:
        if (x.k == T_VAR && x.flags & NUM) put(o, "number");
        else showvar(o, t);
    }
}
static const char *str_of(int t) {
    char *o = sbuf[sbi++ & 7];
    *o = 0;
    int k = ty[find(t)].k;
    if (k == S_EXT || k == S_NIL) showstack(o, t);
    else show(o, t);
    return o;
}

/* While a word with an effect is planned, types older than it are settled: its callers were planned
   with them. far is the ID_DONE of an older pile, since the word can't tell whether it is open when
   the word runs. */
static int settled, far, instn; /* instn: which word that is */
static int built(int id) { return ty[id].k == ID_PILE && ty[id].sym & BUILT; }
static int list_id(int id) {
    return ty[id].k == ID_PILE && id < settled ? far : built(id) ? done : id;
}
/* A type that names itself, with its refs pointing into the pile id. self_ stands for that pile in
 * the type as written. */
static int self_;
static int own_at(int t, int id);
static int at_(int t, int d, int n, int id) {
    t = find(t);
    if (t == d) return n;
    if (t == self_) return id;
    Ty x = ty[t];
    if (own(t)) return own_at(t, id);
    switch (x.k) {
    case R_EXT: {
        int e = at_(x.a, d, n, id), rest = at_(x.b, d, n, id);
        return rext(x.sym, e, rest);
    }
    case T_REC:
    case T_TAG: {
        int row = at_(x.a, d, n, id);
        return mk(x.k, row, 0);
    }
    case T_SEQ:
    case T_REF: {
        int e = at_(x.a, d, n, id), to = at_(x.b, d, n, id);
        return mk(x.k, e, to);
    }
    default: return t;
    }
}
static int own_at(int t, int id) {
    int d = ty[t].def;
    id = list_id(find(id));
    if (!ty[d].b || id == self_) return d;
    if (find(ty[t].b) == id) return t;
    int n = mk(ty[d].k, 0, id);
    ty[n].sym = ty[d].sym;
    ty[n].def = d;
    int row = at_(ty[d].a, d, n, id);
    ty[n].a = row;
    return n;
}

static const char *viol;
static int unify(int a, int b);
#define OWNER \
    "a pile or a stack has one owner, so it can't be named, copied, dropped or put in a " \
    "container. Leave it on the stack, or finish it with build"
static int no(const char *why) {
    viol = why;
    return 0;
}
static int restrict1(int t, int f, Ty x);
/* which: the kinds of container that f forbids. */
static int which(int f) {
    if (f & (NOPILE | NOEACH)) f |= NOGROW | NOSTACK;
    return f & (NOLIST | NOSLOTS | NOGROW | NOSTACK);
}
/* Refuses a pile, a body or both anywhere in t, or a kind of container, now and in whatever t's
 * variables become. */
static int restrict_(int t, int f) {
    step();
    t = find(t);
    Ty x = ty[t];
    if (!f || (own(t) && !(f & NUM)) || (x.shut && (x.passed & f) == f)) return 1;
    int ok = restrict1(t, f, x);
    if (ok && x.shut) ty[t].passed |= (uint16_t)f;
    return ok;
}
static int restrict1(int t, int f, Ty x) {
    if (f & NUM && x.k != T_VAR && x.k != T_INT && x.k != T_FLT &&
        !(x.k == T_RIGID && x.flags & NUM))
        return no("it is neither an int nor a float");
    switch (x.k) {
    case T_VAR:
        f |= x.flags;
        if (f & NOLIST && f & NOSLOTS && f & NOPILE) return no(OWNER);
        ty[t].flags = (uint16_t)f;
        return 1;
    case T_SEQ: return restrict_(x.b, f & NOPILE) && restrict_(x.a, f & (NOPILE | NOFN));
    case T_REC:
    case T_TAG:
    case T_REF: return restrict_(x.a, f);
    case R_EXT: return restrict_(x.a, f) && restrict_(x.b, f);
    case T_FN: return f & NOFN ? no("a body can't be put in a container, compared or printed") : 1;
    case T_SOCK:
        return f & NOPILE ? no("a socket has one owner, so it can't be named, copied, dropped or "
                               "put in a container. Leave it on the stack, and end it with close")
                          : 1;
    case T_RIGID:
        if (x.sym < 0) return which(f) & ~which(x.flags) ? f & NOPILE ? no(OWNER) : 0 : 1;
        return f & NOLIST ? no("this word doesn't take the pile that the ref points into, so it "
                               "can only load from it")
                          : 1;
    case ID_FIX:
        return f & NOSLOTS ? no("slots lie inside the value, which moves, so nothing can point "
                                "into them. Use a pile, or a finished list: [1 2] list")
                           : 1;
    case ID_DONE:
        return f & NOLIST
                   ? no(t == far ? "this word has an effect, and can't tell whether a pile outside "
                                   "it is still open. Pass in both the ref and its pile"
                                 : "a finished list never changes. Copy it into a new one: pile "
                                   "(xs (push) each ...) build")
                   : 1;
    case ID_PILE:
    case ID_SIG:
        if (f & NOPILE) return no(OWNER);
        if (f & NOEACH)
            return no("it is still open, and could change while each goes over it. Loop over its "
                      "view, or over count and peek");
        if (x.sym & STACK)
            return f & NOSTACK ? no("a stack can shrink, so nothing may point into it. Use a pile")
                               : 1;
        return f & NOGROW
                   ? no("a pile only grows, so that what points into it stays good. Use a stack")
                   : 1;
    default: return 1;
    }
}
static int outer, loose; /* loose: adjust met a type that can still change */
static int moved;        /* the newest pile that a variable older than it took in */
static int adjust(int v, int t) {
    step();
    t = find(t);
    if (t == v) return 0;
    Ty x = ty[t];
    if (x.shut) return 1;
    if (own(t)) {
        loose = 1;
        return !x.b || adjust(v, x.b);
    }
    int had = loose, ok;
    switch (x.k) {
    case T_VAR:
    case ID_PILE:
        loose = 1;
        if (x.a > ty[v].a) {
            if (x.k == T_VAR) ty[t].a = ty[v].a;
            else if (x.a > moved) moved = x.a;
        }
        if (x.lvl > ty[v].lvl) ty[t].lvl = ty[v].lvl;
        return 1;
    case T_RIGID:
    case ID_SIG:
        loose = 1;
        if (x.lvl > ty[v].lvl) {
            outer = 1;
            return 0;
        }
        return 1;
    case T_SEQ:
    case T_REF:
    case T_FN:
    case R_EXT:
    case S_EXT:
    case T_REC:
    case T_TAG:
        loose = 0;
        ok = adjust(v, x.a) && (x.k == T_REC || x.k == T_TAG || adjust(v, x.b));
        if (ok && !loose) ty[t].shut = 1;
        loose |= had;
        return ok;
    default: return 1;
    }
}
/* A word's variable for the rest of the stack is newer than that stack. While nothing older took it
   in, it can't lie in the stack, and has no age or level to pass on, so a call doesn't walk
   everything below it. */
static int above(int v, int t) {
    Ty x = ty[v];
    return ty[t].k == S_EXT && t < v && x.a == x.b && x.lvl == lvl && !x.flags;
}
static int bindv(int v, int t) {
    if (above(v, t)) {
        ty[v].to = t;
        return 1;
    }
    if (v < settled) {
        viol = "the type of a name outside this word isn't known when the word is planned";
        return 0;
    }
    outer = 0;
    if (!adjust(v, t)) {
        viol = outer ? "the word's caller picks this type, so a name outside the word can't take it"
               : ty[t].k == T_FN || ty[t].k == S_EXT
                   ? "the type would contain itself. A body with a name runs at one stack depth"
                   : "the type would contain itself. Name it with type, and use that name in the "
                     "effect of the word that makes it";
        return 0;
    }
    if (!restrict_(t, ty[v].flags)) return 0;
    ty[v].to = t;
    return 1;
}
static int rowtake(
    int r, int s, int avoid) { /* the field s of row r, moved to its front; -1 if it has none */
    r = find(r);
    if (ty[r].k == T_VAR) {
        if (r == avoid || r < settled) return -1;
        int f = ty[r].flags, l = ty[r].lvl, age = ty[r].a;
        int t = var_f(f), n = var_f(f);
        ty[t].lvl = ty[n].lvl = l;
        ty[t].a = ty[n].a = age;
        int e = rext(s, t, n);
        ty[r].to = e;
        return e;
    }
    if (ty[r].k != R_EXT) return -1;
    if (ty[r].sym == s) return r;
    int e = rowtake(ty[r].b, s, avoid);
    if (e < 0) return -1;
    int rest = rext(ty[r].sym, ty[r].a, ty[e].b);
    return rext(s, ty[e].a, rest);
}
/* Which field of a record or an either differs, and how, however deep it lies. */
static int in_field(int s, int a, int b) {
    static char w[2][1024];
    static int k;
    if (!viol && (ty[find(a)].k == T_REC || ty[find(a)].k == T_TAG) &&
        ty[find(a)].k == ty[find(b)].k)
        return 0;
    char *o = w[k ^= 1];
    const char *v = viol;
    if (v) snprintf(o, 1024, "in '%s: %.900s", syms[s], v);
    else snprintf(o, 1024, "in '%s: %.400s is not %.400s", syms[s], str_of(a), str_of(b));
    viol = o;
    return 0;
}
/* Whether two refs, or two values with refs in them, may stand for each other: they point into the
   same pile. NOTE: A ref into a list may also meet a ref into an open pile. The pile is then MIXED,
   and nothing stores through a ref into it. Alternative: refuse it. A loop could then not collect a
   ref while its pile is open. */
static int *facts(int in, int id);
static int comparing; /* eq takes refs into any two piles, and puts neither in the other's place */
static int same_pile(int a, int b) {
    a = list_id(find(a));
    b = list_id(find(b));
    int p = ty[a].k == ID_DONE ? b : a, k = ty[p].k;
    if (comparing) return 1;
    if (ty[a + b - p].k == ID_DONE &&
        (k == ID_PILE || k == ID_SIG || (k == T_VAR && !elab && !(ty[p].flags & STORES)))) {
        if (elab) *facts(instn, p) |= MIXED;
        return 1;
    }
    if (unify(a, b)) return 1;
    if (k == T_VAR)
        return a + b - p == done ? no("a finished list never changes, so a ref into it only loads. "
                                      "This ref is stored through, or an effect says that it "
                                      "points into a pile that is still open")
                                 : 0;
    if (ty[a + b - p].k == ID_DONE && k == T_RIGID)
        return no(
            "the ref in the effect points into a pile that only the word's caller knows, and this "
            "one into a list. Without an effect the word can do this, unless it calls itself");
    return no(ty[a].k == T_RIGID || ty[b].k == T_RIGID
                  ? "this word doesn't take the pile that the ref points into, so where it points "
                    "isn't known here"
                  : "these refs point into two different piles");
}
static int lacks(int s) {
    static char w[300];
    if (!viol) {
        snprintf(w, sizeof w, "only one of them has '%.200s", syms[s]);
        viol = w;
    }
    return 0;
}
static int unify(int a, int b) {
    step();
    a = list_id(find(a));
    b = list_id(find(b));
    if (a == b) return 1;
    Ty x = ty[a], y = ty[b];
    if (x.k == T_VAR && (y.k != T_VAR || a > b)) return bindv(a, b);
    if (y.k == T_VAR) return bindv(b, a);
    if (x.k == R_EXT && (y.k == R_EXT || y.k == R_NIL)) {
        int tail = a;
        while (ty[tail].k == R_EXT) tail = find(ty[tail].b);
        int e = rowtake(b, x.sym, tail);
        if (e < 0) return lacks(x.sym);
        return (unify(x.a, ty[e].a) || in_field(x.sym, x.a, ty[e].a)) && unify(x.b, ty[e].b);
    }
    if (x.k == R_NIL && y.k == R_EXT) return lacks(y.sym);
    if ((x.k == T_INT && y.k == T_BOOL) || (x.k == T_BOOL && y.k == T_INT))
        return no("an int is not a bool: compare it, as in n 0 neq, and b (1) (0) if makes an int "
                  "of a bool. and, or and not take bools, and band and bor take ints");
    if ((x.k == T_INT && y.k == T_FLT) || (x.k == T_FLT && y.k == T_INT))
        return no(
            "an int is not a float: itof makes a float of an int, and ftoi an int of a float");
    if (x.k != y.k) {
        if (x.k >= ID_DONE && y.k >= ID_DONE)
            viol = (x.k == ID_DONE && y.k == ID_FIX) || (x.k == ID_FIX && y.k == ID_DONE)
                       ? "slots are not a list. list makes one of them: [1 2] list"
                   : x.k == ID_DONE || y.k == ID_DONE
                       ? "one is still open and the other is a finished list"
                   : x.k == ID_FIX || y.k == ID_FIX
                       ? "slots lie inside the value; a pile and a stack do not"
                       : "a body must hand back the same pile it was given";
        return 0;
    }
    switch (x.k) {
    case T_SEQ: return unify(x.b, y.b) && unify(x.a, y.a);
    case S_EXT:
        if (x.sym != y.sym) ty[a].sym = ty[b].sym = 0; /* fall through */
    case R_EXT: return unify(x.b, y.b) && unify(x.a, y.a);
    case T_FN:
        if (elab) {
            if (x.body == y.body && x.env == y.env) return 1;
            viol = "two different bodies meet, and which one runs must be known before the program "
                   "starts";
            return 0;
        }
        return unify(x.a, y.a) && unify(x.b, y.b);
    case T_REC:
    case T_TAG:
        if (own(a) && own(b))
            return x.def != y.def ? no("these two types have different names")
                                  : same_pile(x.b, y.b);
        if (!unify(x.a, y.a)) return 0;
        if (own(a)) ty[b].to = a;
        else if (own(b)) ty[a].to = b;
        return 1;
    case T_REF: return same_pile(x.b, y.b) && unify(x.a, y.a);
    case T_RIGID:
        return x.sym == y.sym ? 1
               : x.sym < 0 && y.sym < 0
                   ? no("each container in an effect may be of another kind, and here two must be "
                        "of one. Say which, as in int list, or leave the effect out")
                   : 0;
    case T_SOCK: return no("a listener takes clients with accept, and a socket sends and receives");
    case ID_PILE:
        return no((x.sym ^ y.sym) & STACK ? "one is a pile and the other a stack"
                                          : "a body must hand back the same pile it was given");
    case ID_FIX: return x.a == y.a ? 1 : no("how many slots is part of the type");
    case ID_SIG:
        if (x.a == y.a) return 1;
        viol = "a word must hand back its piles in the order it took them";
        return 0;
    default: return 1;
    }
}
/* Settles which containers stand for each other in a and b, before the refs into them are compared.
 */
static void tie(int a, int b) {
    step();
    a = find(a);
    b = find(b);
    if (a == b) return;
    Ty x = ty[a], y = ty[b];
    if (x.k != y.k || own(a) || own(b)) return;
    if (x.k == T_SEQ) unify(x.b, y.b);
    else if (x.k == S_EXT) {
        tie(x.a, y.a);
        tie(x.b, y.b);
    } else if (x.k == T_REC || x.k == T_TAG)
        for (int i = find(x.a); ty[i].k == R_EXT; i = find(ty[i].b))
            for (int j = find(y.a); ty[j].k == R_EXT; j = find(ty[j].b))
                if (ty[i].sym == ty[j].sym) tie(ty[i].a, ty[j].a);
}
static void want(int got, int need, const char *who) {
    viol = NULL;
    nshown = 0;
    if (!unify(got, need)) {
        const char *v = viol, *n = str_of(need), *g = str_of(got);
        if (v && strlen(n) + strlen(g) > 800) err("%s: the two types are not the same: %s", who, v);
        err("%s: expected %s, got %s%s%s", who, n, g, v ? ".\n   " : "", v ? v : "");
    }
}
static void only(int t, int f, const char *who) {
    viol = NULL;
    if (!restrict_(t, f)) err("%s: got %s, but %s.", who, str_of(t), viol);
}

/* Gives a, a type of the second pass, all that the first pass learned about the same name in b. */
static int learn(int a, int b) {
    a = find(a);
    b = find(b);
    Ty x = ty[a], y = ty[b];
    if (a == b || y.k == T_VAR || y.k == T_FN || y.k == ID_PILE) return 1;
    if (own(b)) {
        if (!y.b) return unify(a, b);
        if (!own(a) || x.def != y.def) {
            if (!unify(a, own_at(b, var()))) return 0;
            a = find(a);
        }
        return learn(ty[a].b, y.b);
    }
    if (x.k == T_VAR && (y.k == T_SEQ || y.k == T_REC || y.k == T_TAG || y.k == T_REF)) {
        int e = var(), n = mk(y.k, e, y.k == T_SEQ || y.k == T_REF ? var() : 0);
        if (!bindv(a, n)) return 0;
        x = ty[a = find(a)];
    }
    if (y.k == R_NIL || y.k == R_EXT) {
        for (; ty[b].k == R_EXT; b = find(ty[b].b)) {
            int e = rowtake(a, ty[b].sym, -1);
            if (e < 0 || !learn(ty[e].a, ty[b].a)) return 0;
            a = find(ty[e].b);
        }
        return ty[b].k == T_VAR || unify(a, b);
    }
    if (y.k == T_REF && x.k == T_REF && ty[find(y.b)].k == ID_DONE && ty[find(x.b)].k != T_VAR)
        return learn(x.a, y.a); /* open here, built by the end of the first pass */
    if (y.k == T_SEQ || y.k == T_REF) return x.k == y.k && learn(x.a, y.a) && learn(x.b, y.b);
    if (y.k == T_REC || y.k == T_TAG) return learn(x.a, y.a);
    return unify(a, b);
}

/* A word's copy of its general type. A pile the word makes is a new pile at each call. What it
   built by its end is a list, but in the type of a body it takes, which ran before that, a pile:
   the second pass knows which it was. */
static struct {
    int turn, to;
} *copied;
static int ccopied, turn_, infn; /* what each type became in the copy of this turn. A record of
                                    piles is large, so a search would be slow */
static int copy_(int t) {
    step();
    t = find(t);
    Ty x = ty[t];
    int inner = infn > 1;
    if (built(t) && !inner) return done;
    if (own(t)) return x.b ? own_at(t, copy_(x.b)) : t;
    if ((x.k == T_VAR || x.k == ID_PILE) && x.lvl != GEN) return t;
    if (x.k == T_INT || x.k == T_BOOL || x.k == T_FLT || x.k == T_SYM || x.k == T_BYTE ||
        x.k == T_SOCK || x.k == R_NIL || x.k == S_NIL || x.k == ID_DONE || x.k == T_RIGID ||
        x.k == ID_SIG || x.k == ID_FIX)
        return t;
    int key = 2 * t + (inner && x.k != T_VAR && x.k != ID_PILE);
    if (key < ccopied && copied[key].turn == turn_) return copied[key].to;
    int n;
    if (x.k == T_VAR) n = var_f(x.flags);
    else if (x.k == ID_PILE) {
        n = mk(ID_PILE, ++serial, 0);
        ty[n].sym = x.sym & STACK;
    } else {
        infn += x.k == T_FN;
        int a = copy_(x.a), b = x.k == T_REC || x.k == T_TAG ? 0 : copy_(x.b);
        infn -= x.k == T_FN;
        n = mk(x.k, a, b);
        ty[n].sym = x.sym;
    }
    if (key >= ccopied) {
        int from = ccopied;
        ccopied = 2 * cty;
        copied = realloc(copied, (size_t)ccopied * sizeof *copied);
        if (!copied) err("out of memory for types");
        memset(copied + from, 0, (size_t)(ccopied - from) * sizeof *copied);
    }
    copied[key].turn = turn_;
    copied[key].to = n;
    return n;
}
static int inst(int t) {
    turn_++;
    return copy_(t);
}
static void gen(int t) {
    step();
    t = find(t);
    Ty x = ty[t];
    if (own(t)) {
        if (x.b) gen(x.b);
        return;
    }
    if (x.k == T_VAR || x.k == ID_PILE) {
        if (x.lvl > lvl && x.lvl != GEN) ty[t].lvl = GEN;
        return;
    }
    if (x.k == T_SEQ || x.k == T_REF || x.k == T_FN || x.k == R_EXT || x.k == S_EXT) {
        gen(x.a);
        gen(x.b);
    } else if (x.k == T_REC || x.k == T_TAG) gen(x.a);
}

/* ---- types as written in an effect ---- */
typedef struct {
    int name, t;
} Named;
static Named nm[64];
static int nnm, npile, rigid_, claiming, pids[64], pst[64],
    npids; /* claiming: the effect is of a body, whose piles and refs are those that it was found to
              have */
static int sigpile(int st) {
    if (claiming) {
        int p = var_f(NOLIST | NOSLOTS | (st ? NOGROW : NOSTACK));
        if (!rigid_) ty[p].lvl = GEN;
        return p;
    }
    int n = npile++;
    if (n == 64) err("more than 64 piles in one effect");
    if (n >= npids) {
        npids = n + 1;
        pst[n] = st;
        if (rigid_) {
            pids[n] = mk(ID_SIG, n, 0);
            ty[pids[n]].sym = st;
        } else {
            pids[n] = var_f(NOLIST | NOSLOTS | (st ? NOGROW : NOSTACK));
            ty[pids[n]].lvl = GEN;
        }
    }
    if (pst[n] != st)
        err("a word gives back its piles and stacks in the order it took them, and here a %s "
            "stands for a %s",
            st ? "stack" : "pile", st ? "pile" : "stack");
    return pids[n];
}
static int tparse(Nodes *l, int *i);
static void only(int t, int f, const char *who);
/* In an effect, a ref points into the pile there whose elements have its type. With no such pile,
   it points into one that only the caller knows. */
static struct {
    char *of;
    int id, pile, many;
} reg[32];
static int nreg, in_type;
static int region(int t, int pile) {
    if (in_type) return self_;
    const char *k = str_of(t);
    int i = 0;
    while (i < nreg && strcmp(reg[i].of, k)) i++;
    if (i == 32) err("refs to more than 32 types in one effect");
    if (i == nreg) {
        reg[nreg].of = strdup(k);
        reg[nreg].id = reg[nreg].pile = -1;
        reg[nreg++].many = 0;
    }
    if (pile >= 0) {
        if (reg[i].pile >= 0 && find(reg[i].pile) != find(pile)) reg[i].many = 1;
        reg[i].pile = pile;
        return pile;
    }
    if (reg[i].id < 0) reg[i].id = var();
    return reg[i].id;
}
static void regions(void) {
    for (int i = 0; i < nreg; i++) {
        int v = reg[i].id, p = reg[i].pile;
        if (v >= 0) {
            if (reg[i].many && claiming) {
                if (!rigid_) ty[v].lvl = GEN;
                continue;
            }
            if (reg[i].many)
                err("this word takes two piles of %s, so which one a ref points into isn't known. "
                    "Take one of them",
                    reg[i].of);
            if (p >= 0) ty[v].to = p;
            else if (rigid_ && claiming)
                ;
            else if (rigid_) {
                p = mk(T_RIGID, 0, 0);
                ty[p].sym = sym(reg[i].of);
                ty[v].to = p;
            } else ty[v].lvl = GEN;
        }
        free(reg[i].of);
    }
    nreg = 0;
}
static Bind *tenv, *lookup(Bind *e, int s);
static int tnamed(int s);
static int field_in(int s, int t, int r) {
    return ty[r].k == R_EXT && strcmp(syms[ty[r].sym], syms[s]) > 0
               ? rext(ty[r].sym, ty[r].a, field_in(s, t, ty[r].b))
               : rext(s, t, r);
} /* by name, however written, since region compares types as text */
/* What a name stands for in all of the effect: a type that the caller picks, or with more, the
 * fields that a record may have beyond those written */
static int named(int s, int flags, int more) {
    int key = more ? -1 - s : s, t;
    for (int k = 0; k < nnm; k++)
        if (nm[k].name == key) return nm[k].t;
    if (rigid_) {
        t = mk(T_RIGID, 0, 0);
        ty[t].sym = s;
        ty[t].flags = (uint16_t)flags;
    } else {
        t = var_f((claiming ? 0 : NOPILE | NOFN) | flags);
        ty[t].lvl = GEN;
    } /* a claim leaves it to the body whether a pile may stand here */
    if (nnm == 64) err("more than 64 type names");
    nm[nnm++] = (Named){key, t};
    return t;
}
static int trow(Nodes *l) {
    int r = rnil, more = -1;
    for (int i = 0; i < l->n;) {
        if (l->v[i].k != N_SYM) err("a record type is {'name type ...}");
        int s = l->v[i++].sym;
        if (i == l->n) {
            if (in_type) err("'%s has no type here", syms[s]);
            more = named(s, 0, 1);
            break;
        }
        for (int q = r; q != rnil; q = ty[q].b)
            if (ty[q].sym == s) err("'%s is in this type twice", syms[s]);
        int t = tparse(l, &i);
        r = field_in(s, t, r);
    }
    if (more < 0) return r;
    if (r == rnil) return more;
    int q = r;
    while (ty[q].b != rnil) q = ty[q].b;
    ty[q].b = more;
    return r;
}
/* What a container may be, as an error or --show names it: list-or-slots. 0 when w names none.
   NOTE: Each container that a word takes is of a kind that its caller picks, a T_RIGID with a sym
   below 0. One in what it gives, or in what a body of its takes or gives, is of the kind that the
   body makes it: [int container ([int container] [int])] [int] (apply) is true. Alternative: a name
   for a kind, so that an effect can say that two are of one. Only a word like eq needs it, and such
   a word says which kind it takes, or goes without an effect. */
typedef struct {
    int t, flags, side;
} Kind;
static Kind kinds_[64];
static int nkinds, side_, in_body,
    any_kind; /* those of an effect, to see that a body takes each of them */
static int kind(int flags) {
    int t = var_f(flags);
    if (rigid_ && !side_ && !in_body && !any_kind) {
        ty[t].k = T_RIGID;
        ty[t].sym = -t;
    }
    if (nkinds == 64) err("more than 64 kinds of container in one effect");
    kinds_[nkinds++] = (Kind){t, which(flags), side_};
    return t;
}
static int kinds(const char *w) {
    static const char *k[] = {"list", "pile", "stack", "slots"};
    int is[4] = {0}, n = 0;
    if (!strcmp(w, "container")) return kind(0);
    for (;; w += 4) {
        int i = 0;
        while (i < 4 && strncmp(w, k[i], strlen(k[i]))) i++;
        if (i == 4) return 0;
        is[i] = 1;
        n++;
        w += strlen(k[i]);
        if (!*w) break;
        if (strncmp(w, "-or-", 4)) return 0;
    }
    return n < 2 ? 0
                 : kind((is[0] ? 0 : NOLIST) | (is[3] ? 0 : NOSLOTS) |
                        (is[1] || is[2] ? (is[1] ? 0 : NOGROW) | (is[2] ? 0 : NOSTACK) : NOPILE));
}
static int tparse(Nodes *l, int *i) { /* one type: an atom, then list, pile or either after it */
    if (*i >= l->n) err("a type is missing");
    Node *n = &l->v[(*i)++];
    int t = -1, rec = 0;
    if (n->k == N_SYM && in_type)
        err("a type that names itself can't have '%s, a type its user picks: every use of the name "
            "is the same type",
            syms[n->sym]);
    int num = n->k == N_WORD && !in_type && !strcmp(syms[n->sym], "number")
                  ? NUM
                  : 0; /* an int or a float, and the same one in all of the effect */
    if (n->k == N_SYM || num) t = named(n->sym, num, 0);
    /* a body. What lies below what it takes is what the word was found to keep there */
    else if (n->k == N_BODY && n->x.n == 2 && n->x.v[0].k == N_LIST && n->x.v[1].k == N_LIST) {
        if (!claiming)
            err("a word that calls itself can't take or give a body, and neither can a type");
        int rest = var(), s[2];
        if (!rigid_) ty[rest].lvl = GEN;
        in_body++;
        for (int k = 0; k < 2; k++) {
            s[k] = rest;
            for (int j = 0; j < n->x.v[k].x.n;) {
                int e = tparse(&n->x.v[k].x, &j);
                s[k] = mk(S_EXT, s[k], e);
            }
        }
        in_body--;
        t = mk(T_FN, s[0], s[1]);
    } else if (n->k == N_REC) {
        t = mk(T_REC, trow(&n->x), 0);
        rec = 1;
    } else if (n->k == N_WORD) {
        const char *w = syms[n->sym];
        t = !strcmp(w, "int")        ? tint
            : !strcmp(w, "bool")     ? tbool
            : !strcmp(w, "float")    ? tflt
            : !strcmp(w, "sym")      ? tsym
            : !strcmp(w, "byte")     ? tbyte
            : !strcmp(w, "str")      ? tstr()
            : !strcmp(w, "socket")   ? tsock
            : !strcmp(w, "listener") ? tlisten
                                     : tnamed(n->sym);
        if (t < 0) err("'%s' is not a type", w);
    } else
        err("a type is int, float, number, byte, bool, sym, str, 'a, {'name type}, or one of these "
            "with list, pile, stack, 4 slots, ref or either after it, or ([takes] [gives]), a "
            "body");
    int piled = *i < l->n && l->v[*i].k == N_WORD && !strcmp(syms[l->v[*i].sym], "pile");
    if (own(t) && ty[t].b && !piled) t = own_at(t, region(t, -1));
    for (; *i < l->n && (l->v[*i].k == N_WORD || l->v[*i].k == N_SLOTS); ++*i) {
        if (l->v[*i].k == N_SLOTS) {
            t = seq(t, mk(ID_FIX, (int)l->v[*i].i, 0));
            continue;
        }
        const char *w = syms[l->v[*i].sym];
        if (!strcmp(w, "list")) t = seq(t, done);
        else if (!strcmp(w, "pile")) {
            int p = sigpile(0);
            region(t, p);
            t = seq(own(t) ? own_at(t, p) : t, p);
        } else if (!strcmp(w, "stack")) t = seq(t, sigpile(STACK));
        else if (!strcmp(w, "ref")) {
            only(t, NOPILE | NOFN, "ref");
            t = mk(T_REF, t, region(t, -1));
        } else if (!strcmp(w, "either") && rec) t = mk(T_TAG, ty[t].a, 0);
        else {
            int k = kinds(w);
            if (!k) break;
            if (!claiming || in_type)
                err(in_type ? "a type that names itself can't have %s, a choice of its user: every "
                              "use of the name is the same type"
                            : "a word that calls itself says which container it takes, and %s "
                              "names more than one",
                    w);
            if (!rigid_) ty[k].lvl = GEN;
            t = seq(t, k);
        }
        rec = 0;
    }
    return t;
}
/* The nth pile a word gives back is the nth it took. */
static int tsig(Node *n, int rigid) {
    nnm = npids = nshown = nkinds = 0;
    rigid_ = rigid;
    int rest = rigid ? mk(T_RIGID, 0, 0) : var();
    if (rigid) ty[rest].sym = sym("rest");
    else ty[rest].lvl = GEN;
    int s[2];
    int cnt[2];
    for (int k = 0; k < 2; k++) {
        npile = 0;
        side_ = k;
        Nodes *l = k ? &n->y : &n->x;
        s[k] = rest;
        for (int i = 0; i < l->n;) {
            int t = tparse(l, &i);
            s[k] = mk(S_EXT, s[k], t);
        }
        cnt[k] = npile;
    }
    regions();
    if (cnt[0] != cnt[1])
        err("'%s takes %d piles and gives %d; a word with an effect gives back each pile it takes",
            syms[n->sym], cnt[0], cnt[1]);
    return mk(T_FN, s[0], s[1]);
}

/* ---- names ---- */
typedef struct {
    int t, slot, inst, stamp, sym;
} Var;
struct Bind {
    Bind *of; /* what an import brought here */
    int *self, sym, at;
    Nodes *body, *type;
    Bind *env;
    int scheme;
    Node *sig;
    Var *var;
    Bind *next;
    int prelude, stamp;
    Nodes *in; /* the brackets that hold its effect */
};
static Nodes *brackets;
static int stamps;
static Bind *planning;
static Bind *lookup(Bind *e, int s) {
    for (; e; e = e->next)
        if (e->sym == s) return e->of ? e->of : e;
    return NULL;
}
/* A type's name stands for what it was given, so each use of one with piles in it means new piles.
 */
/* Whether t is met again inside t with no list between: such a value would have no end. */
static int endless(int t, int in) {
    in = find(in);
    Ty x = ty[in];
    if (x.k == R_EXT) return endless(t, x.a) || endless(t, x.b);
    if (x.k == T_REC || x.k == T_TAG) {
        int f = find(x.a);
        return in == t || endless(t, f);
    }
    return x.k == T_SEQ && ty[find(x.b)].k == ID_FIX && endless(t, x.a);
}
static int has_self(int t) {
    t = find(t);
    Ty x = ty[t];
    if (own(t)) return x.b;
    return t == self_ ||
           ((x.k == R_EXT || x.k == T_SEQ || x.k == T_REF) && (has_self(x.b) || has_self(x.a))) ||
           ((x.k == T_REC || x.k == T_TAG) && has_self(x.a));
}
static int tnamed(int s) {
    Bind *b = lookup(tenv, s), *o = tenv;
    if (!b || !b->type) return -1;
    if (*b->self) return *b->self;
    int self = says(b->type, s), i = 0, t;
    if (self) *b->self = var();
    tenv = self ? b : b->next;
    int was = in_type;
    if (self) in_type = 1;
    t = tparse(b->type, &i);
    in_type = was;
    if (i != b->type->n) err("'%s stands for more than one type", syms[s]);
    tenv = o;
    if (self) {
        t = find(t);
        if (ty[t].k != T_REC && ty[t].k != T_TAG)
            err("'%s names itself, so it must be a record or an either", syms[s]);
        ty[*b->self].to = t;
        if (endless(t, ty[t].a))
            err("'%s lies inside itself, so it would have no end. Put it in a list: %s list",
                syms[s], syms[s]);
        ty[t].sym = s;
        ty[t].def = t;
        ty[t].b = has_self(ty[t].a) ? self_ : 0;
        only(ty[t].a, NOPILE | NOFN, syms[s]);
        *b->self = t;
    }
    return t;
}
static Bind *bind_(Bind **e, int s) {
    Bind *o = lookup(*e, s);
    const char *w = syms[s];
    if (!w[0] || w[0] == '\'' || (w[w[0] == '-'] >= '0' && w[w[0] == '-'] <= '9'))
        err("'%s can't be a name: %s", w,
            !w[0]          ? "it has no letters"
            : w[0] == '\'' ? "it would read as a symbol"
                           : "it would read as a number");
    int form = (strchr(".=#", w[0]) && w[0] && w[1]) || !strcmp(w, "let") || !strcmp(w, "at") ||
               !strcmp(w, "edit") || !strcmp(w, "set") || !strcmp(w, "with") || !strcmp(w, "ask") ||
               !strcmp(w, "tag") || !strcmp(w, "case") || !strcmp(w, "slots") || !strcmp(w, "of") ||
               !strcmp(w, "effect") || !strcmp(w, "type") || !strcmp(w, "import");
    if (o || form || is_prim(s)) {
        int f = o && !o->prelude ? file_at(o->at) : 0;
        err("'%s' is already defined%s%s. Names are never rebound; pick another", syms[s],
            !o || o->prelude ? " by the language"
            : f              ? " in "
                             : "",
            f ? place(o->at) : "");
    }
    Bind *b = calloc(1, sizeof *b);
    b->sym = s;
    b->at = user_at;
    b->scheme = -1;
    b->prelude = prelude_on;
    b->stamp = ++stamps;
    b->next = *e;
    *e = b;
    return b;
}

/* ---- the plan: what the second pass leaves for the code writer ---- */
enum {
    IR_CONST,
    IR_STR,
    IR_NAME,
    IR_LET,
    IR_SWAP,
    IR_BIN,
    IR_UN,
    IR_EQ,
    IR_IF,
    IR_WHILE,
    IR_EACH,
    IR_DIP,
    IR_EDIT,
    IR_FIELD,
    IR_AT,
    IR_REC,
    IR_TAG,
    IR_CASE,
    IR_LIST,
    IR_PILE,
    IR_BUILD,
    IR_PUSH,
    IR_POUR,
    IR_EMPTY,
    IR_POP,
    IR_PEEK,
    IR_PUT,
    IR_COUNT,
    IR_SLICE,
    IR_VIEW,
    IR_REF,
    IR_LOAD,
    IR_STORE,
    IR_SLOTS,
    IR_WRITE,
    IR_READ,
    IR_ARGS,
    IR_MILLIS,
    IR_DATETIME,
    IR_EVENT,
    IR_FILL,
    IR_PLAY,
    IR_QUEUED,
    IR_TCP,
    IR_FAIL,
    IR_SCOPE,
    IR_CALL
};
typedef struct IR IR;
typedef struct {
    IR **v;
    int n, c;
} IRs;
struct IR {
    int k, s0, s1, a, b, nres, at, t, who;
    I i;
    char *w;
    Var *var;
    IRs x, y;
    Bind *f;
    IRs *cl;
    int ncl;
    int *cs;
};
static IRs *out;
static int cur, low, dead;
static U used;
static int show_, shell_; /* shell_: names lie at one place from line to line */
static int who;           /* the word that the walk is at */
static IR *emit(int k, int s0) {
    IR *r = calloc(1, sizeof *r);
    r->k = k;
    r->s0 = s0;
    r->s1 = cur;
    r->at = user_at;
    r->who = who;
    if (!elab) return r;
    if (out->n == out->c)
        out->v = realloc(out->v, sizeof(IR *) * (size_t)(out->c = out->c ? 2 * out->c : 8));
    out->v[out->n++] = r;
    return r;
}
/* How many values a stack holds. Each node keeps its answer in def, once the stack has a bottom
 * that can't change. */
static int count(int s) {
    int n = 0, top = s = find(s);
    for (; ty[s].k == S_EXT && !ty[s].def; s = find(ty[s].a)) n++;
    if (ty[s].k != S_EXT && ty[s].k != S_NIL) return n;
    n += ty[s].k == S_EXT ? ty[s].def : 0;
    for (int d = n; top != s; top = find(ty[top].a)) ty[top].def = d--;
    return n;
}
static int pop(const char *who) {
    cur = find(cur);
    if (ty[cur].k == T_VAR) {
        int r = var(), t = var();
        ty[r].lvl = ty[t].lvl = ty[cur].lvl;
        ty[r].a = ty[t].a = ty[cur].a;
        int e = mk(S_EXT, r, t);
        ty[cur].to = e;
        cur = e;
    }
    if (ty[cur].k != S_EXT) err("%s needs another value, but the stack is empty here", who);
    int t = ty[cur].b;
    cur = find(ty[cur].a);
    if (elab && !dead) {
        int h = count(cur);
        if (h < low) low = h;
    }
    return t;
}
static void push(int t) { cur = mk(S_EXT, cur, t); }
/* A place on the stack knows the symbol that lies there when it was written right here: its sym is
   that symbol and 1. Where two ways meet with different ones, neither is known. A body is checked
   before any call of it, so it knows nothing of what it takes. */
static int known(void) {
    int c = find(cur);
    return ty[c].k == S_EXT ? ty[c].sym : 0;
}
static void walk(Nodes *l, Bind *env);
static void walk1(Node *n, Bind **env);
/* Runs a body's own plan into its own list, and says how many cells at the top it left or touched.
 */
static int since; /* the serial when the body being walked began */
static int first; /* in the first walk of a loop, whose plan is dropped */
/* Refuses a pile made after since in t, and any socket when since is 0. from is how many types
   there were at since: a stack older than that holds a newer pile only when a variable in it took
   one in, so the walk stops there. */
static void own_piles(int t, int since, int from, const char *who) {
    step();
    t = find(t);
    Ty x = ty[t];
    if (own(t) || (x.k == S_EXT && t < from && moved <= since)) return;
    if (x.k == T_SOCK && !since) err("%s ends with a socket still open. End it with close", who);
    if (built(t) && x.a > since)
        err("%s puts a pile it made in the place of one it was given. Hand back the one it was "
            "given, and keep refs into two piles apart. Two refs of one type in an effect point "
            "into one pile",
            who);
    if (x.k == ID_PILE && x.a > since)
        err("%s ends with a pile it made still open. Finish it with build in the same body", who);
    if (x.k == T_SEQ || x.k == R_EXT || x.k == S_EXT) {
        own_piles(x.a, since, from, who);
        own_piles(x.b, since, from, who);
    } else if (x.k == T_REC || x.k == T_TAG) own_piles(x.a, since, from, who);
}
static int plan(Nodes *l, Bind *env, IRs *to) {
    IRs *o = out;
    int l0 = low, b0 = since;
    since = ++serial;
    low = count(cur);
    out = to;
    walk(l, env);
    out = o;
    since = b0;
    int res = count(cur) - low;
    if (low > l0) low = l0;
    return res < 0 ? 0 : res;
}
static int run(int f, IRs *to, const char *who) {
    f = find(f);
    int s = serial, from = nty;
    if (ty[f].k == T_FN && ty[f].body) {
        int n = plan(ty[f].body, ty[f].env, to);
        own_piles(cur, s, from, "this body");
        return n;
    }
    if (elab) err("%s: which body runs here isn't known before the program starts", who);
    int o = var(), w = mk(T_FN, cur, o);
    if (ty[f].k == T_FN) {
        nshown = 0;
        viol = NULL;
        if (!unify(ty[f].a, cur)) {
            const char *v = viol;
            err("%s: its body takes %s, but the stack is %s%s%s", who, str_of(ty[f].a), str_of(cur),
                v ? ".\n   " : "", v ? v : "");
        }
        cur = find(ty[f].b);
    } else {
        want(f, w, who);
        cur = find(o);
    }
    return 0;
}
static int infer(Nodes *l, Bind *env, int lit) {
    int d0 = dead, c = cur, in = var(), s = serial, from = nty;
    cur = in;
    walk(l, env);
    int f = mk(T_FN, in, cur);
    if (lit) {
        own_piles(in, s, from, "this body");
        own_piles(cur, s, from, "this body");
    }
    cur = c;
    dead = d0;
    return f;
}
/* What build gives for what its body left: each pile it owns becomes a list. */
static int has_pile(int t) {
    t = find(t);
    Ty x = ty[t];
    if (own(t)) return 0;
    return x.k == ID_PILE || (x.k == T_SEQ && has_pile(x.b)) ||
           ((x.k == T_REC || x.k == T_TAG) && has_pile(x.a)) ||
           (x.k == R_EXT && (has_pile(x.a) || has_pile(x.b)));
}
static int finish(int t) {
    t = find(t);
    Ty x = ty[t];
    if (own(t)) return t;
    if (x.k == T_VAR) {
        only(t, NOPILE, "build");
        return t;
    }
    if (x.k == T_SEQ) {
        int id = find(x.b);
        if (ty[id].k == ID_DONE || ty[id].k == ID_FIX ||
            (ty[id].k == T_VAR && ty[id].flags & (NOPILE | NOEACH)))
            return t;
        if (ty[id].k != ID_PILE || (elab && ty[id].a < since))
            err("build can only finish a pile or a stack made in the same body");
        if (elab) used &= ~((U)1 << ty[id].b);
        ty[id].sym |= BUILT;
        ty[id].def = ++serial;
        return seq(x.a, done);
    }
    if (x.k == T_REC) {
        int f[256], n = 0, r = find(x.a);
        for (; ty[r].k == R_EXT; r = find(ty[r].b)) {
            if (n == 256) err("a record of more than 256 fields");
            f[n++] = r;
        }
        if (ty[r].k == T_VAR) only(r, NOPILE, "build");
        while (n--) {
            int e = finish(ty[f[n]].a);
            r = rext(ty[f[n]].sym, e, r);
        }
        return mk(T_REC, r, 0);
    }
    if (x.k == T_TAG) {
        int r = find(x.a);
        if (lone(t) && has_pile(ty[r].a)) {
            unify(ty[r].b, rnil);
            int e = finish(ty[r].a);
            return mk(T_TAG, rext(ty[r].sym, e, rnil), 0);
        }
        only(t, NOPILE, "build");
    }
    return t;
}
enum { LANES = 32 };
static int lane(void) {
    int l = 0;
    while (used >> l & 1) l++;
    if (l == LANES) err("more than %d piles are open at once", LANES);
    return l;
}
static int opt(int t) { return mk(T_TAG, rext(sym("ok"), t, rext(sym("no"), tunit, rnil)), 0); }
/* The same for a place in a container. Its 'no holds {'of int 'place int}: how many there are, and
 * which was asked for */
static int opt_at(int t) {
    int row = field_in(sym("of"), tint, field_in(sym("place"), tint, rnil)),
        no_ = mk(T_REC, row, 0);
    return mk(T_TAG, rext(sym("ok"), t, rext(sym("no"), no_, rnil)), 0);
}

enum {
    P_NONE,
    P_SWAP,
    P_DIP,
    P_APPLY,
    P_IF,
    P_WHILE,
    P_FAIL,
    P_BUILD,
    P_PILE,
    P_STACK,
    P_PUSH,
    P_POUR,
    P_EMPTY,
    P_POP,
    P_COUNT,
    P_PEEK,
    P_PUT,
    P_EACH,
    P_SLICE,
    P_VIEW,
    P_REF,
    P_LOAD,
    P_STORE,
    P_EQ,
    P_TRUE,
    P_FALSE,
    P_AND,
    P_OR,
    P_SHOW,
    P_WRITE,
    P_READ,
    P_LS,
    P_STRFLT,
    P_UTF8,
    P_READAT,
    P_ARGS,
    P_MILLIS,
    P_DATETIME,
    P_CALENDAR,
    P_EVENT,
    P_FILL,
    P_PLAY,
    P_QUEUED,
    P_CONNECT,
    P_TLS,
    P_LISTEN,
    P_ACCEPT,
    P_RECV,
    P_SEND,
    P_CLOSE,
    P_BIN
};
static const char *date_names[] = {
    "year", "month", "day", "hour", "minute", "second", "weekday", "yearday", "dst"};
static const char *event_names[] = {
    "tick", "keydown", "keyup", "text", "mousedown", "mouseup", "mousemove", "resize"};
static int headless, windows; /* windows: this run may use event and rect */
static const char *prim_names[] = {"", "swap", "dip", "apply", "if", "while", "fail", "build",
    "pile", "stack", "push", "pour", "empty", "pop", "count", "peek", "put", "each", "slice",
    "view", "ref", "load", "store", "eq", "true", "false", "and", "or", "show", "write", "read",
    "ls", "str-float", "str-utf8", "read-at", "args", "millis", "datetime", "calendar", "event",
    "rect", "play", "queued", "connect", "connect-tls", "listen", "accept", "recv", "send", "close",
    "add", "sub", "mul", "band", "bor", "bxor", "shl", "shr", "lt", "div", "mod", "ge", "atan2",
    "itof", "ftoi", "sqrt", "exp", "log", "itob", "neg", "btoi", "float-bits", "bits-float", NULL};
enum {
    B_ADD,
    B_SUB,
    B_MUL,
    B_BAND,
    B_BOR,
    B_BXOR,
    B_SHL,
    B_SHR,
    B_LT,
    B_DIV,
    B_MOD,
    B_GE,
    B_ATAN2,
    U_ITOF,
    U_FTOI,
    U_SQRT,
    U_EXP,
    U_LOG,
    U_ITOB,
    U_NEG,
    U_BTOI,
    U_FBITS,
    U_BITSF
}; /* from U_BTOI on, only the type changes */
static int *prim_of, cprim;
static int is_prim(int s) { return s < cprim ? prim_of[s] : 0; }

static int fixed_(int l) {
    l = find(l);
    return ty[l].k == T_SEQ && ty[find(ty[l].b)].k == ID_FIX;
}
static void prim(int p, int s) {
    const char *w = syms[s];
    int s0 = cur;
    IR *r;
    switch (p) {
    case P_SWAP: {
        int kb = known(), b = pop(w), ka = known(), a = pop(w);
        push(b);
        ty[cur].sym = kb;
        push(a);
        ty[cur].sym = ka;
        emit(IR_SWAP, s0);
        break;
    }
    case P_APPLY: {
        int f = pop(w);
        IRs x = {0};
        run(f, elab ? out : &x, w);
        break;
    }
    case P_DIP: {
        int f = pop(w), a = pop(w);
        r = emit(IR_DIP, s0);
        r->a = a;
        run(f, &r->x, w);
        r->b = cur;
        push(a);
        r->s1 = cur;
        break;
    }
    case P_IF: {
        int e = pop(w), t = pop(w);
        want(pop(w), tbool, "if's test");
        int c = cur, d0 = dead;
        U u0 = used;
        r = emit(IR_IF, s0);
        r->a = c;
        run(t, &r->x, w);
        int c1 = cur, d1 = dead;
        U u1 = used;
        cur = c;
        dead = d0;
        used = u0;
        run(e, &r->y, w);
        nshown = 0;
        viol = NULL;
        if (!unify(c1, cur)) {
            const char *v = viol;
            err("if: one branch leaves %s and the other %s%s%s", str_of(c1), str_of(cur),
                v ? ".\n   " : "", v ? v : "");
        }
        dead = dead && d1;
        if (!dead) used = d1 ? used : u1;
        cur = find(cur);
        r->s1 = cur;
        break;
    }
    /* NOTE: The second pass walks a loop's body twice, each time with piles and names of its own,
       and plans it from the second walk. So what a turn keeps for the next is checked as what it is
       by then: a pile that is a list, or a body whose names have new values. Alternative: one walk,
       and a stamp on each thing that a turn makes. Each kind of thing needs its own rule, and the
       one that is forgotten is a hole. A loop inside a first walk is walked once, so a body is
       walked once more for each loop around it, not twice as often. */
    case P_WHILE:
    case P_EACH: {
        int each = p == P_EACH, f = pop(w), q = pop(w), c = cur, e = var_f(NOPILE | NOFN), l0 = low,
            d0 = dead, twice = elab && !first, after = c;
        U u0 = used;
        if (each) want(q, seq(e, var_f(NOEACH)), w);
        r = emit(each ? IR_EACH : IR_WHILE, s0);
        r->a = c;
        r->i = q;
        r->t = e;
        for (int k = !twice; k < 2; k++) {
            first += twice && !k;
            later += twice && k;
            r->x = r->y = (IRs){0};
            cur = c;
            dead = d0;
            used = u0;
            low = count(c);
            if (each) {
                push(e);
                r->b = cur;
                run(f, &r->x, w);
            } else {
                run(q, &r->x, "while's test");
                want(pop(w), tbool, "while's test");
                r->b = after = cur;
                run(f, &r->y, "while's body");
            }
            nshown = 0;
            viol = NULL;
            if (!unify(cur, c)) {
                const char *v = viol;
                err("%s: a turn starts with %s but ends with %s%s%s", w, str_of(c), str_of(cur),
                    v ? ".\n   " : "", v ? v : "");
            }
            first -= twice && !k;
            later -= twice && k;
        }
        r->nres = count(c) - low;
        if (!each) r->t = cur;
        if (low > l0) low = l0;
        dead = d0;
        cur = find(after);
        r->s1 = cur;
        break;
    }
    /* NOTE: fail takes any value, so (fail) else stops on a 'no and shows its reason. Alternative:
     * a word of its own for that. It costs a name, and hides the reason that a program could have
     * answered. */
    case P_FAIL: {
        int a = pop(w), text = 1;
        only(a, NOPILE | NOFN, w);
        if (elab) text = is_text(a);
        if (!text) {
            push(tstr());
            r = emit(IR_READ, s0);
            r->i = P_SHOW;
            r->a = lane();
            r->t = a;
            s0 = cur;
        }
        r = emit(IR_FAIL, s0);
        r->t = a;
        cur = var();
        dead = 1;
        break;
    }
    case P_PILE:
    case P_STACK: {
        int id = mk(ID_PILE, ++serial, 0);
        ty[id].sym = p == P_STACK ? STACK : 0;
        if (elab) {
            int l = lane();
            ty[id].b = l;
            used |= (U)1 << l;
        }
        push(seq(var_f(NOPILE | NOFN), id));
        r = emit(IR_PILE, s0);
        r->a = ty[id].b;
        r->b = id;
        break;
    }
    case P_BUILD: {
        int f = pop(w), q = pop(w);
        if (ty[find(q)].k == T_VAR)
            err("build needs its starting value right before it, as in: pile (...) build");
        push(q);
        r = emit(IR_BUILD, s0);
        r->a = cur;
        r->nres = run(f, &r->x, w);
        r->b = cur;
        int g = pop(w);
        viol = NULL;
        nshown = 0;
        if (!unify(g, q)) {
            const char *v = viol;
            err("build: its body was given %s but left %s%s%s", str_of(q), str_of(g),
                v ? ".\n   " : "", v ? v : "");
        }
        r->t = q;
        push(finish(q));
        r->s1 = cur;
        break;
    }
    case P_PUSH: {
        int v = pop(w), l = pop(w), e = var_f(NOPILE | NOFN);
        want(l, seq(e, var_f(NOLIST)), w);
        want(v, e, "push's value");
        push(l);
        r = emit(IR_PUSH, s0);
        r->t = e;
        r->b = l;
        break;
    }
    case P_POUR: {
        want(pop(w), tint, "pour's end");
        want(pop(w), tint, "pour's start");
        int l = pop(w), q = pop(w), e = var_f(NOPILE | NOFN);
        want(l, seq(e, var_f(NOLIST | NOSLOTS)), w);
        want(q, seq(e, var_f(NOLIST | NOSLOTS)), w);
        push(q);
        push(l);
        r = emit(IR_POUR, s0);
        r->t = e;
        break;
    }
    case P_EMPTY: {
        int l = pop(w), e = var_f(NOPILE | NOFN);
        want(l, seq(e, var_f(NOLIST | NOGROW)), w);
        push(l);
        r = emit(IR_EMPTY, s0);
        r->b = l;
        break;
    }
    case P_POP: {
        int l = pop(w), e = var_f(NOPILE | NOFN);
        want(l, seq(e, var_f(NOLIST | NOGROW)), w);
        push(l);
        push(opt(e));
        r = emit(IR_POP, s0);
        r->t = e;
        r->b = l;
        break;
    }
    case P_PUT: {
        int i = pop(w), v = pop(w), l = pop(w), e = var_f(NOPILE | NOFN);
        want(i, tint, "put's index");
        want(l, seq(e, var_f(NOLIST)), w);
        want(v, e, "put's value");
        push(l);
        push(opt_at(tunit));
        r = emit(IR_PUT, s0);
        r->t = e;
        r->b = l;
        break;
    }
    case P_COUNT: {
        int l = pop(w), e = var_f(NOPILE | NOFN);
        want(l, seq(e, var()), w);
        push(l);
        push(tint);
        r = emit(IR_COUNT, s0);
        r->b = l;
        break;
    }
    case P_PEEK: {
        want(pop(w), tint, "peek's index");
        int l = pop(w), e = var_f(NOPILE | NOFN);
        want(l, seq(e, var()), w);
        push(l);
        push(opt_at(e));
        r = emit(IR_PEEK, s0);
        r->t = e;
        r->b = l;
        break;
    }
    case P_SLICE: {
        want(pop(w), tint, "slice's end");
        want(pop(w), tint, "slice's start");
        int l = pop(w), e = var_f(NOPILE | NOFN);
        want(l, seq(e, done), w);
        push(l);
        r = emit(IR_SLICE, s0);
        r->t = e;
        break;
    }
    case P_VIEW: {
        int l = pop(w), e = var_f(NOPILE | NOFN);
        want(l, seq(e, var_f(NOLIST | NOSTACK | NOSLOTS)), w);
        push(l);
        push(seq(e, done));
        r = emit(IR_VIEW, s0);
        r->b = l;
        break;
    }
    case P_REF: {
        want(pop(w), tint, "ref's index");
        int l = pop(w), e = var_f(NOPILE | NOFN), id = var_f(NOSTACK | NOSLOTS);
        want(l, seq(e, id), w);
        push(l);
        push(opt_at(mk(T_REF, e, id)));
        r = emit(IR_REF, s0);
        r->t = e;
        break;
    }
    case P_LOAD: {
        int e = var_f(NOPILE | NOFN);
        want(pop(w), mk(T_REF, e, var()), w);
        push(e);
        r = emit(IR_LOAD, s0);
        r->t = e;
        break;
    }
    /* NOTE: A ref's type holds the pile it points into, so storing through a ref into some other
       pile, or into a finished list, is refused before the program runs. Alternative: store takes
       the pile and compares addresses. */
    case P_STORE: {
        int q = pop(w), v = pop(w), e = var_f(NOPILE | NOFN),
            id = var_f(NOLIST | NOSTACK | NOSLOTS | STORES);
        want(q, mk(T_REF, e, id), w);
        want(v, e, "store's value");
        r = emit(IR_STORE, s0);
        r->t = e;
        r->b = id;
        break;
    }
    case P_EQ: {
        int b = pop(w), a = pop(w);
        comparing = 1;
        want(b, a, w);
        comparing = 0;
        only(a, NOPILE | NOFN, w);
        push(tbool);
        r = emit(IR_EQ, s0);
        r->t = a;
        break;
    }
    case P_TRUE:
    case P_FALSE:
        push(tbool);
        r = emit(IR_CONST, s0);
        r->i = p == P_TRUE;
        break;
    case P_AND:
    case P_OR:
        want(pop(w), tbool, w);
        want(pop(w), tbool, w);
        push(tbool);
        r = emit(IR_BIN, s0);
        r->a = p == P_AND ? B_BAND : B_BOR;
        break;
    case P_SHOW: {
        int a = pop(w);
        only(a, NOPILE | NOFN, w);
        push(tstr());
        r = emit(IR_READ, s0);
        r->i = p;
        r->a = lane();
        r->t = a;
        break;
    }
    case P_WRITE:
        want(pop(w), tstr(), "write's text");
        want(pop(w), tstr(), "write's path");
        push(mk(T_TAG, rext(sym("ok"), tunit, rext(sym("no"), tstr(), rnil)), 0));
        r = emit(IR_WRITE, s0);
        r->a = lane();
        break;
    case P_READAT: want(pop(w), tint, w); want(pop(w), tint, w); /* fall through */
    case P_READ:
    case P_LS:
        want(pop(w), tstr(), w);
        push(mk(T_TAG,
            rext(sym("ok"), p == P_LS ? seq(tstr(), done) : tstr(), rext(sym("no"), tstr(), rnil)),
            0));
        r = emit(IR_READ, s0);
        r->i = p;
        r->a = lane();
        break;
    case P_STRFLT:
        want(pop(w), tstr(), w);
        push(opt(tflt));
        r = emit(IR_READ, s0);
        r->i = p;
        r->a = lane();
        break;
    case P_UTF8:
        want(pop(w), tstr(), w);
        push(mk(T_TAG, rext(sym("ok"), tstr(), rext(sym("no"), tint, rnil)), 0));
        r = emit(IR_READ, s0);
        r->i = p;
        r->a = lane();
        break;
    case P_ARGS:
        push(seq(tstr(), done));
        r = emit(IR_ARGS, s0);
        r->a = lane();
        break;
    case P_MILLIS:
        push(tint);
        emit(IR_MILLIS, s0);
        break;
    case P_DATETIME:
    case P_CALENDAR: {
        if (p == P_CALENDAR)
            for (int i = 0; i < 3; i++) want(pop(w), tint, w);
        int row = rnil;
        for (int i = 0; i < 9; i++) row = field_in(sym(date_names[i]), i == 8 ? tbool : tint, row);
        push(mk(T_REC, row, 0));
        r = emit(IR_DATETIME, s0);
        r->t = row;
        r->i = p;
        break;
    }
    case P_CONNECT:
    case P_TLS:
    case P_LISTEN:
    case P_ACCEPT:
    case P_RECV:
    case P_SEND:
    case P_CLOSE: {
#ifdef __EMSCRIPTEN__
        err("'%s' is not in the wasm build: a browser has no TCP sockets", w);
#endif
        int own = p == P_ACCEPT ? tlisten : tsock,
            ok = p == P_CONNECT || p == P_TLS || p == P_ACCEPT ? tsock
                 : p == P_LISTEN                               ? tlisten
                 : p == P_RECV                                 ? tstr()
                                                               : tunit;
        if (p == P_CLOSE) {
            int q = find(pop(w));
            if (ty[q].k != T_SOCK && (elab || ty[q].k != T_VAR))
                want(q, tsock, w); /* or a listener: the second pass knows */
            r = emit(IR_TCP, s0);
            r->i = p;
            r->a = lane();
            break;
        }
        if (p == P_CONNECT || p == P_TLS || p == P_LISTEN || p == P_RECV)
            want(pop(w), tint, p == P_RECV ? "recv's most bytes" : "the port");
        if (p == P_CONNECT || p == P_TLS || p == P_SEND) want(pop(w), tstr(), w);
        if (p >= P_ACCEPT) {
            want(pop(w), own, w);
            push(own);
        }
        push(mk(T_TAG, rext(sym("ok"), ok, rext(sym("no"), tstr(), rnil)), 0));
        r = emit(IR_TCP, s0);
        r->i = p;
        r->a = lane();
        break;
    }
    case P_EVENT:
    case P_FILL:
    case P_PLAY:
    case P_QUEUED:
        if (!windows)
            err(shell_ ? "'%s' needs a window, and the shell has none. Put the program in a file"
                       : "'%s' needs a window, and this is the terminal build. Build it with "
                         "-DSLAP_SDL, or pass --headless to run without one",
                w);
        if (p == P_FILL) {
            for (int i = 0; i < 5; i++) want(pop(w), tint, "rect");
            emit(IR_FILL, s0);
            break;
        }
        if (p == P_PLAY) {
            want(pop(w), tstr(), w);
            want(pop(w), tint, w);
            emit(IR_PLAY, s0);
            break;
        }
        if (p == P_QUEUED) {
            push(tint);
            emit(IR_QUEUED, s0);
            break;
        }
        {
            int xy = mk(T_REC, field_in(sym("x"), tint, field_in(sym("y"), tint, rnil)), 0),
                wh = mk(T_REC, field_in(sym("w"), tint, field_in(sym("h"), tint, rnil)), 0),
                row = rnil;
            for (int i = 0; i < 8; i++)
                row = rext(sym(event_names[i]),
                    i < 3    ? tint
                    : i == 3 ? tstr()
                    : i < 7  ? xy
                             : wh,
                    row);
            push(opt(mk(T_TAG, row, 0)));
            r = emit(IR_EVENT, s0);
            r->a = lane();
            break;
        }
    default: {
        int b = p - P_BIN;
        if (b >= U_ITOF) {
            int t = b == U_NEG                                   ? var_f(NUM)
                    : b == U_ITOF || b == U_ITOB || b == U_BITSF ? tint
                    : b == U_BTOI                                ? tbyte
                                                                 : tflt;
            want(pop(w), t, w);
            push(b == U_NEG                                   ? t
                 : b == U_FTOI || b == U_BTOI || b == U_FBITS ? tint
                 : b == U_ITOB                                ? tbyte
                                                              : tflt);
            r = emit(IR_UN, s0);
            r->a = b;
            r->t = t;
            break;
        }
        /* NOTE: add takes two ints or two floats, by a limit on a type variable. Alternative: a
         * word for each, as fplus. A word that adds then needs one of itself for each too. */
        int t = b == B_ATAN2                                         ? tflt
                : b <= B_MUL || b == B_LT || b == B_DIV || b == B_GE ? var_f(NUM)
                                                                     : tint;
        want(pop(w), t, w);
        want(pop(w), t, w);
        push(b == B_LT || b == B_GE ? tbool : t);
        r = emit(IR_BIN, s0);
        r->a = b;
        r->t = t;
    }
    }
}

/* What a body says of itself must hold for any type that its caller picks. It then narrows the type
   that was found. who is the name it gets, or 0. NOTE: A claim is checked and changes nothing else:
   only a word that calls itself gets a frame. Alternative: a frame for each effect. A word could
   then take no body, and make no pile. */
static int claim(Node *n, int f, Bind *env, int who_) {
    Node q = *n;
    q.x = n->y.v[0].x;
    q.y = n->y.v[1].x;
    q.sym = who_;
    claiming = 1;
    char w[160] = "this body";
    if (who_) snprintf(w, 160, "'%s", syms[who_]);
    for (int rigid = 1;; rigid = 0) {
        tenv = env;
        lvl++;
        int g = inst(f), t = tsig(&q, rigid);
        if (!rigid) t = inst(t);
        viol = NULL;
        int side = 0;
        for (int k = 0; k < 2; k++)
            if (!side && !unify(k ? ty[g].b : ty[g].a, k ? ty[t].b : ty[t].a)) side = k + 1;
        lvl--;
        int less = 0;
        for (int i = 0; rigid && !side && i < nkinds; i++) {
            Ty x = ty[find(kinds_[i].t)];
            if ((x.k != T_VAR && x.k != T_RIGID) || which(x.flags) != kinds_[i].flags) {
                less = 1;
                side = kinds_[i].side + 1;
                viol = NULL;
            }
        }
        if (side) {
            const char *v = viol, *what = side == 1 ? "takes" : "gives";
            nshown = 0;
            if (!less) {
                g = inst(f);
                if (side == 1 && !v) {
                    any_kind = 1;
                    t = tsig(&q, 1);
                    any_kind = 0;
                    if (!unify(ty[g].a, ty[t].a)) g = inst(f);
                }
            }
            t = tsig(&q, 1);
            if (side == 2 && !less) unify(ty[g].a, ty[t].a);
            hide_rest = 1;
            const char *says_ = str_of(side == 1 ? ty[t].a : ty[t].b);
            hide_rest = 1;
            const char *is = str_of(side == 1 ? ty[g].a : ty[g].b);
            hide_rest = 0;
            err("%s says that it %s %s, but it %s %s%s%s", w, what, says_, what, is,
                v ? ".\n   " : "", v ? v : "");
        }
        if (!rigid) {
            claiming = 0;
            gen(g);
            return g;
        }
    }
}
static int walked; /* words, in this pass */
/* The name that a word takes from the stack. NOTE: It must be known before the program runs, since
   a record's type holds its names. Alternative: look a field up while it runs. A record is then a
   table, and each of its fields costs a search. */
static int name_of(Node *n) {
    static const char *words[] = {[N_LET] = "let",
        [N_AT] = "at",
        [N_EDIT] = "edit",
        [N_SET] = "set",
        [N_WITH] = "with",
        [N_TAG] = "tag"};
    const char *w = n->w ? n->w : words[n->k];
    int s0 = cur, k = known(), t = ty[find(cur)].k == S_NIL ? 0 : pop(w);
    if (!t || (ty[find(t)].k != T_SYM && ty[find(t)].k != T_VAR))
        err("%s needs a 'name before it", w);
    if (!k)
        err("%s: which name this is must be known before the program runs, and this one comes from "
            "a call or a choice. Write it here, as in: 'x %s",
            w, w);
    Var *v = calloc(1, sizeof *v);
    v->t = tsym;
    v->slot = -1;
    v->inst = instn;
    IR *r = emit(IR_LET, s0);
    r->var = v;
    r->t = tsym;
    return k - 1;
}
static Bind *language[2]; /* each pass's names of the prelude */
static void walk1(Node *n, Bind **env);
static void bodies(Bind *b, Bind *to);
static void walk_node(Node *n, Bind **env) {
    if (!n->prelude) user_at = n->at;
    int y = n->sym < 0 ? name_of(n) : n->sym, s0 = cur;
    IR *r;
    if (++walked > WORDS_MAX) too_long(WORDS_MAX, "words");
    switch (n->k) {
    case N_INT:
        push(tint);
        r = emit(IR_CONST, s0);
        r->i = n->i;
        break;
    case N_FLT:
        push(tflt);
        r = emit(IR_CONST, s0);
        r->i = n->i;
        break;
    case N_SYM:
        push(tsym);
        ty[cur].sym = n->sym + 1;
        r = emit(IR_CONST, s0);
        r->i = n->sym;
        break;
    case N_STR:
        push(tstr());
        r = emit(IR_STR, s0);
        r->i = n->i;
        r->w = n->w;
        break;
    case N_BODY: {
        int f;
        if (elab) {
            f = mk(T_FN, 0, 0);
            ty[f].body = &n->x;
            ty[f].env = *env;
        } else {
            if (n->y.n) lvl++;
            f = infer(&n->x, *env, 1);
            if (n->y.n) {
                lvl--;
                gen(f);
                f = inst(claim(n, f, *env, 0));
            }
        }
        push(f);
        break;
    }
    case N_LIST:
    case N_REC: {
        Nodes *outer = brackets;
        brackets = &n->x;
        int c = cur, e = var_f(NOPILE | NOFN), row = rnil, m = 0, k = 0, *lab = NULL;
        Bind *en = *env;
        if (!elab) cur = snil;
        int h0 = count(cur), d0 = dead;
        if (n->k == N_LIST) {
            for (int i = 0; i < n->x.n; i++) walk1(&n->x.v[i], &en);
            if (!dead && ty[find(cur)].k == T_VAR) err("a literal can't hold code that fails");
            m = count(cur) - h0;
            int s = find(cur);
            for (int i = 0; i < m; i++, s = find(ty[s].a)) want(ty[s].b, e, "an element");
        } else {
            lab = calloc((size_t)n->x.n + 1, sizeof *lab);
            for (int i = 0; i < n->x.n; m++) {
                if (n->x.v[i].k != N_SYM) err("a record is {'name value ...}");
                int s = n->x.v[i++].sym;
                for (int q = 0; q < m; q++)
                    if (lab[q] == s) err("'%s is in this record twice", syms[s]);
                lab[m] = s;
                do {
                    if (i >= n->x.n) err("'%s has no value in this record", syms[s]);
                    walk1(&n->x.v[i++], &en);
                    k = count(cur) - h0;
                } while (k <= m ? 1 : i < n->x.n && n->x.v[i].k != N_SYM);
                if (k != m + 1)
                    err("'%s has %d values in this record; it takes one", syms[s], k - m);
            }
        }
        int top = cur, t;
        if (dead && !d0) err("a literal can't hold code that fails");
        if (n->k == N_LIST) t = seq(e, mk(ID_FIX, m, 0));
        else {
            int s = find(cur);
            for (int i = m; i--; s = find(ty[s].a)) row = rext(lab[i], ty[s].b, row);
            t = mk(T_REC, row, 0);
        }
        cur = c;
        push(t);
        r = emit(n->k == N_LIST ? IR_LIST : IR_REC, s0);
        r->a = top;
        r->b = m;
        r->cs = lab;
        r->t = e;
        brackets = outer;
        break;
    }
    case N_SLOTS:
        push(seq(var_f(NOPILE | NOFN), mk(ID_FIX, (int)n->i, 0)));
        emit(IR_SLOTS, s0);
        break;
    case N_LET: {
        int ks = known(), t = pop(n->w ? n->w : "let");
        char q[160];
        snprintf(q, 160, n->w ? "case" : "'%s let", syms[y]);
        only(t, NOPILE, q);
        if (!elab && !lvl) n->learned = t;
        else if (elab && n->learned && !learn(t, n->learned))
            err("%s: its type differs between the two passes: a bug in slap", q);
        Bind *b = bind_(env, y);
        b->var = calloc(1, sizeof(Var));
        b->var->t = t;
        b->var->slot = -1;
        b->var->sym = ks;
        b->var->inst = instn;
        b->var->stamp = b->stamp;
        r = emit(IR_LET, s0);
        r->var = b->var;
        r->t = t;
        break;
    }
    case N_DEF: {
        Bind *o = lookup(*env, n->sym), *b;
        int s = serial;
        if (o && o->sig && !o->body && o->in != brackets)
            err("'%s has its effect outside of these brackets, so its body goes there too",
                syms[n->sym]);
        if (o && o->sig && !o->body) {
            if (!elab) {
                lvl++;
                tenv = *env;
                int sg = tsig(o->sig, 1);
                int c = cur;
                cur = ty[sg].a;
                char q[160];
                walk(&n->x, *env);
                snprintf(q, 160, "'%s", syms[n->sym]);
                want(cur, ty[sg].b, q);
                own_piles(cur, s, 0, q);
                cur = c;
                lvl--;
            }
            o->body = &n->x;
            o->env = *env;
            break;
        }
        int f = -1;
        if (!elab) {
            lvl++;
            f = infer(&n->x, *env, 0);
            lvl--;
            gen(f);
            if (n->y.n) f = claim(n, f, *env, n->sym);
        }
        b = bind_(env, n->sym);
        b->body = &n->x;
        b->env = b->next;
        b->scheme = f;
        if (show_ && !elab && !n->prelude && !file_at(n->at)) {
            nshown = 0;
            hide_rest = same_rest(ty[f].a, ty[f].b);
            char i[4096] = "", o[4096] = "";
            if (!hide_rest && ty[rest_of(ty[f].b)].lvl == GEN &&
                !leads(ty[f].a,
                    rest_of(ty[f].b))) { /* not even a body from outside says what is left */
                printf("'%s never comes back, so it has no effect\n", syms[n->sym]);
                break;
            }
            showstack(i, ty[f].a);
            showstack(o, ty[f].b);
            hide_rest = 0;
            printf("%s %s (...) effect '%s let\n", i, o, syms[n->sym]);
        }
        break;
    }
    case N_TYPE: {
        static const char *own[] = {"int", "bool", "float", "sym", "byte", "str", "list", "pile",
            "stack", "slots", "ref", "either", "socket", "listener"};
        for (int i = 0; i < 14; i++)
            if (!strcmp(own[i], syms[n->sym])) err("'%s is already a type", own[i]);
        Bind *b = bind_(env, n->sym);
        b->type = &n->x;
        b->self = &n->learned; /* one type for both passes */
        if (!n->x.n) err("'%s stands for no type", syms[n->sym]);
        break;
    }
    case N_SIG: {
        tenv = *env;
        Bind *b = bind_(env, n->sym);
        b->sig = n;
        b->in = brackets;
        b->scheme = tsig(n, 0);
        break;
    }
    case N_IMPORT: {
        File *f = &files[n->i];
        char q[160];
        snprintf(q, sizeof q, "%s", shown_path((int)n->i));
        if (ty[find(cur)].k != S_NIL)
            err("import needs an empty stack, and it holds %s", str_of(cur));
        if (!f->walked[elab]) {
            Nodes *outer = brackets;
            brackets = &f->nodes;
            Bind *e = language[elab];
            for (int i = 0; i < f->nodes.n; i++) walk1(&f->nodes.v[i], &e);
            bodies(e, language[elab]);
            brackets = outer;
            user_at = n->at;
            if (dead) err("%s ends in code that fails", q);
            if (ty[find(cur)].k != S_NIL)
                err("%s leaves %s on the stack. A file that is imported only defines", q,
                    str_of(cur));
            f->env[elab] = e;
            f->walked[elab] = 1;
        }
        int m = 0;
        for (Bind *b = f->env[elab]; b != language[elab]; b = b->next) m += !b->of;
        Bind **v = calloc((size_t)m + 1, sizeof *v);
        for (Bind *b = f->env[elab]; b != language[elab]; b = b->next)
            if (!b->of) v[--m] = b;
        /* its own names, and not those that it imports */
        for (; v[m]; m++) {
            Bind *o = lookup(*env, v[m]->sym);
            if (o == v[m]) continue;
            if (o) {
                err("'%s' is defined twice for this file: in %s, and in %s. Names are never "
                    "rebound, so one of them needs another",
                    syms[v[m]->sym], o->prelude ? "the language" : shown_path(file_at(v[m]->at)),
                    place(o->at));
            }
            Bind *b = calloc(1, sizeof *b);
            b->of = v[m];
            b->sym = v[m]->sym;
            b->at = n->at;
            b->next = *env;
            *env = b;
        }
        free(v);
        break;
    }
    case N_AT: {
        int q = pop("at"), t = var_f(NOPILE), rest = var_f(NOPILE);
        want(q, mk(T_REC, rext(y, t, rest), 0), "at");
        push(t);
        r = emit(IR_AT, s0);
        r->a = y;
        r->t = q;
        break;
    }
    case N_EDIT: {
        const char *w = n->w ? n->w : "edit";
        int f = pop(w), q = pop(w), t = var(), rest = var();
        want(q, mk(T_REC, rext(y, t, rest), 0), w);
        r = emit(IR_EDIT, s0);
        r->i = y;
        r->t = q;
        int below = count(cur), l0 = low;
        push(t);
        r->a = cur;
        low = below + 1;
        run(f, &r->x, w);
        r->b = cur;
        int g = pop(w);
        r->nres = low < below;
        if (low > l0) low = l0;
        push(mk(T_REC, rext(y, g, rest), 0));
        r->s1 = cur;
        break;
    }
    case N_SET: {
        int v = pop("set"), q = pop("set"), t = var_f(NOPILE), rest = var();
        want(q, mk(T_REC, rext(y, t, rest), 0), "set");
        push(mk(T_REC, rext(y, v, rest), 0));
        r = emit(IR_FIELD, s0);
        r->i = y;
        r->t = q;
        break;
    }
    case N_WITH: {
        int v = pop("with"), q = pop("with"), rest = var(), in;
        want(q, mk(T_REC, rest, 0), "with");
        for (in = find(rest); ty[in].k == R_EXT; in = find(ty[in].b))
            if (ty[in].sym == y)
                err("with: the record has '%s already. set gives it another value", syms[y]);
        push(mk(T_REC, rext(y, v, rest), 0));
        r = emit(IR_FIELD, s0);
        r->i = y;
        r->t = q;
        r->a = 1;
        break;
    }
    case N_TAG: {
        int t = pop("tag");
        push(mk(T_TAG, rext(y, t, var()), 0));
        r = emit(IR_TAG, s0);
        r->a = y;
        break;
    }
    case N_CASE: {
        int v = pop("case"), c = cur, m = n->x.n / 2, row = rnil, any = sym("_");
        int *pt = calloc((size_t)m, sizeof(int));
        if (n->x.v[2 * m - 2].sym == any) row = var_f(NOPILE);
        for (int i = m; i--;) {
            if (n->x.v[2 * i].sym == any) {
                if (i != m - 1) err("'_ must be case's last clause");
                continue;
            }
            for (int j = 0; j < i; j++)
                if (n->x.v[2 * j].sym == n->x.v[2 * i].sym)
                    err("case has two '%s clauses", syms[n->x.v[2 * i].sym]);
            row = rext(n->x.v[2 * i].sym, pt[i] = var(), row);
        }
        want(v, mk(T_TAG, row, 0), "case");
        r = emit(IR_CASE, s0);
        r->a = c;
        r->t = v;
        r->ncl = m;
        r->cl = calloc((size_t)m, sizeof(IRs));
        r->cs = calloc((size_t)m * 2, sizeof(int));
        int res = -1, d0 = dead, alld = 1;
        U u0 = used, ur = used;
        for (int i = 0; i < m; i++) {
            cur = c;
            dead = d0;
            used = u0;
            r->cs[2 * i] = n->x.v[2 * i].sym;
            if (n->x.v[2 * i].sym != any) push(pt[i]);
            r->cs[2 * i + 1] = cur;
            Nodes *b = &n->x.v[2 * i + 1].x;
            int f;
            if (elab) {
                f = mk(T_FN, 0, 0);
                ty[f].body = b;
                ty[f].env = *env;
            } else f = infer(b, *env, 1);
            run(f, &r->cl[i], "case");
            if (!dead) {
                alld = 0;
                ur = used;
            }
            if (res < 0) res = cur;
            else {
                nshown = 0;
                viol = NULL;
                if (!unify(res, cur)) {
                    const char *vv = viol;
                    err("case: '%s leaves %s, but the clauses before it leave %s%s%s",
                        syms[n->x.v[2 * i].sym], str_of(cur), str_of(res), vv ? ".\n   " : "",
                        vv ? vv : "");
                }
            }
        }
        dead = alld;
        used = ur;
        cur = find(res);
        r->s1 = cur;
        break;
    }
    case N_WORD: {
        Bind *b = lookup(*env, n->sym);
        const char *w = syms[n->sym];
        int p = is_prim(n->sym);
        if (p) {
            prim(p, n->sym);
            break;
        }
        if (!b)
            for (int i = 1; i < nfiles; i++)
                for (Bind *o = files[i].env[elab]; o; o = o->next)
                    if (o->sym == n->sym && !o->of && !o->prelude)
                        err("'%s' is not defined here. %s defines it, and a file sees only what it "
                            "imports itself",
                            w, shown_path(i));
        if (!b) {
            const char *lib = library_of(w);
            if (lib)
                err("'%s' is not defined. examples/lib/%s defines it: import that file first", w,
                    lib);
        }
        if (!b)
            err("'%s' is not defined. A word that calls itself says what it takes and gives: "
                "[takes] [gives] (body) effect '%s let",
                w, w);
        if (b->type) err("'%s' is a type, not a word", w);
        if (b->var) {
            if (elab && instn && b->var->inst != instn) {
                if (b->var->inst)
                    err("'%s is a name of the word around '%s. A word with an effect runs in its "
                        "own frame, so pass it in",
                        w, syms[planning->sym]);
                if (b->var->stamp > planning->stamp)
                    err("'%s must have its value before '%s's effect, since '%s can be called from "
                        "there on",
                        w, syms[planning->sym], syms[planning->sym]);
            }
            push(b->var->t);
            ty[cur].sym = b->var->sym;
            r = emit(IR_NAME, s0);
            r->var = b->var;
            break;
        }
        if (elab && b->sig && !b->body && !instn) err("'%s is called before its body", w);
        if (!elab || b->sig) {
            int f = inst(b->scheme);
            nshown = 0;
            viol = NULL;
            int nin = b->sig ? count(ty[f].a) : 0, nout = b->sig ? count(ty[f].b) : 0,
                sigin = ty[f].a;
            if (elab)
                for (int i = 0; i < nin; i++) pop(w);
            tie(s0, sigin);
            viol = NULL;
            if (!unify(s0, sigin)) {
                const char *v = viol;
                err("%s: it takes %s, but the stack is %s%s%s", w, str_of(sigin), str_of(s0),
                    v ? ".\n   " : "", v ? v : "");
            }
            cur = find(ty[f].b);
            if (b->sig) {
                r = emit(IR_CALL, sigin);
                r->f = b;
                r->a = nin;
                r->b = nout;
                int hi = 0;
                while (used >> hi) hi++;
                r->i = hi;
                r->t = ++serial;
            }
            break;
        }
        r = emit(IR_SCOPE, s0);
        r->nres = plan(b->body, b->env, &r->x);
        r->s1 = cur;
        break;
    }
    }
}
static void walk1(Node *n, Bind **env) {
    int w = who;
    who = n->k == N_WORD ? n->sym : 0;
    walk_node(n, env);
    who = w;
}
static void bodies(Bind *b, Bind *to) {
    for (; b != to; b = b->next)
        if (b->sig && !b->body) {
            user_at = b->at;
            err("'%s has an effect but no body", syms[b->sym]);
        }
}
static void walk(Nodes *l, Bind *env) {
    Bind *e = env;
    int at = user_at;
    Nodes *outer = brackets;
    brackets = l;
    for (int i = 0; i < l->n; i++) walk1(&l->v[i], &e);
    bodies(e, env);
    user_at = at;
    brackets = outer;
}

/* ---- layout ----
   A record's fields lie in one order whatever order they were written in. A tagged value is its
   tag, then room for its largest payload. */
typedef struct {
    int s, t, o;
} Field;
static int size(int t);
/* A record lies, and prints, with its fields sorted by name. */
static int fields(int row, Field *f) {
    int n = 0;
    for (int r = find(row); ty[r].k == R_EXT; r = find(ty[r].b)) {
        if (n == 256) err("a record of more than 256 fields");
        int i = n++;
        while (i && strcmp(syms[f[i - 1].s], syms[ty[r].sym]) > 0) {
            f[i] = f[i - 1];
            i--;
        }
        f[i].s = ty[r].sym;
        f[i].t = ty[r].a;
    }
    for (int i = 0, o = 0; i < n; i++) {
        f[i].o = o;
        o += size(f[i].t);
    }
    return n;
}
#define LOC (1 << 24) /* a place from here on is a name's, not the stack's */
static int fits(int64_t z) {
    if (z > 1 << 20)
        err("a value here takes %lld words, and the most is 1048576. Slots lie inside the value: "
            "use a pile, or list",
            (long long)z);
    return (int)z;
}
static int size(int t) {
    t = find(t);
    if (ty[t].sz >= 0) return ty[t].sz;
    Ty x = ty[t];
    int64_t z = 0;
    switch (x.k) {
    case T_INT:
    case T_BOOL:
    case T_FLT:
    case T_SYM:
    case T_BYTE:
    case T_SOCK:
    case T_REF: z = 1; break;
    case T_SEQ: z = ty[find(x.b)].k == ID_FIX ? 1 + (int64_t)ty[find(x.b)].a * size(x.a) : 2; break;
    case T_REC:
    case T_TAG: {
        for (int r = find(x.a); ty[r].k == R_EXT; r = find(ty[r].b)) {
            int q = size(ty[r].a);
            if (x.k == T_REC) z = fits(z + q);
            else if (q > z) z = q;
        }
        if (x.k == T_TAG && !lone(t)) z++;
        break;
    }
    default: break;
    }
    return ty[t].sz = fits(z);
}
static int end(int s) {
    s = find(s);
    if (ty[s].k != S_EXT) return 0;
    if (ty[s].sz < 0) {
        int e = end(ty[s].a) + size(ty[s].b);
        if (e >= LOC) err("the stack here is deeper than %d words", LOC);
        ty[s].sz = e;
    }
    return ty[s].sz;
}
/* Whether a value can lead to memory made while it was made: a list, a ref, a body, or a pile of
 * those. */
static int holds(int t) {
    step();
    t = find(t);
    Ty x = ty[t];
    switch (x.k) {
    case T_SEQ:
        if (ty[find(x.b)].k == ID_FIX) return holds(x.a);
        return ty[find(x.b)].k == ID_DONE || ty[find(x.b)].k == T_VAR || holds(x.a);
    case T_FN:
    case T_REF: return 1;
    case T_REC:
    case T_TAG:
        for (int r = find(x.a); ty[r].k == R_EXT; r = find(ty[r].b))
            if (holds(ty[r].a)) return 1;
        return 0;
    default: return 0;
    }
}
static int holds_top(int s, int n) {
    for (s = find(s); n-- > 0 && ty[s].k == S_EXT; s = find(ty[s].a))
        if (holds(ty[s].b)) return ty[s].b;
    return -1;
}

/* ---- instances: one per word with an effect and the types it runs at ---- */
typedef struct {
    Bind *b;
    int in[64], out[64], nin, nout, s0, s1, start, frame, stacks, frees, win, wout, facts[64];
    IRs ir;
} Fn;
static Fn **fns;
static int nfns;
static int *facts(int in, int id) {
    id = find(id);
    return ty[id].k == ID_SIG ? &fns[in]->facts[ty[id].a] : &ty[id].sym;
}
static int frozen_p[64], nfrozen,
    called; /* called: when the word was. A pile built after that was open then */
static int freeze(int t) {
    step();
    t = find(t);
    Ty x = ty[t];
    if (built(t) && x.def < called) return done;
    if (own(t)) return x.b ? own_at(t, ty[find(x.b)].k == T_VAR ? done : freeze(x.b)) : t;
    switch (x.k) {
    case T_VAR: return x.flags & NUM ? tint : tunit;
    case ID_PILE:
    case ID_SIG: {
        int i = 0;
        while (
            i < nfrozen && !(x.k == ID_SIG ? ty[frozen_p[i]].k == ID_SIG && ty[frozen_p[i]].a == x.a
                                           : frozen_p[i] == t))
            i++;
        if (i == 64) err("more than 64 piles in one effect");
        if (i == nfrozen) frozen_p[nfrozen++] = t;
        int n = mk(ID_SIG, i, 0);
        ty[n].sym = x.sym & STACK;
        return n;
    }
    case T_SEQ: {
        int e = freeze(x.a), id = find(x.b);
        id = ty[id].k == T_VAR ? done : freeze(id);
        return seq(e, id);
    }
    case T_REC:
    case T_TAG: {
        Field f[256];
        int n = fields(x.a, f), r = rnil;
        while (n--) {
            int e = freeze(f[n].t);
            r = rext(f[n].s, e, r);
        }
        return mk(x.k, r, 0);
    }
    case T_REF: {
        int e = freeze(x.a), id = find(x.b);
        id = ty[id].k == T_VAR ? done : freeze(id);
        return mk(T_REF, e, id);
    }
    case T_FN: err("a word with an effect can't take or give a body"); return 0;
    default: return t;
    }
}
static int same(int a, int b) {
    step();
    a = find(a);
    b = find(b);
    if (a == b) return 1;
    Ty x = ty[a], y = ty[b];
    if (own(a) || own(b)) return own(a) && own(b) && x.def == y.def && same(x.b, y.b);
    if (x.k != y.k) return 0;
    switch (x.k) {
    case T_SEQ:
    case T_REF:
    case R_EXT: return (x.k != R_EXT || x.sym == y.sym) && same(x.a, y.a) && same(x.b, y.b);
    case T_REC:
    case T_TAG: return same(x.a, y.a);
    case ID_SIG:
    case ID_FIX: return x.a == y.a && x.sym == y.sym;
    default: return 1;
    }
}
static int instance(IR *r) {
    int in[64], ou[64];
    if (r->a > 64 || r->b > 64) err("more than 64 values in one effect");
    nfrozen = 0;
    called = r->t;
    int s = find(r->s0);
    for (int i = r->a; i--; s = find(ty[s].a)) in[i] = ty[s].b;
    s = find(r->s1);
    for (int i = r->b; i--; s = find(ty[s].a)) ou[i] = ty[s].b;
    for (int i = 0; i < r->a; i++) in[i] = freeze(in[i]);
    for (int i = 0; i < r->b; i++) ou[i] = freeze(ou[i]);
    r->nres = nfrozen;
    r->cs = malloc(sizeof frozen_p);
    memcpy(r->cs, frozen_p, sizeof frozen_p);
    for (int k = 0; k < nfns; k++)
        if (fns[k]->b == r->f) {
            int ok = 1;
            for (int i = 0; ok && i < r->a; i++) ok = same(in[i], fns[k]->in[i]);
            for (int i = 0; ok && i < r->b; i++) ok = same(ou[i], fns[k]->out[i]);
            if (ok) return k;
        }
    if (nfns > 2000)
        err("'%s makes it more than 2000 words with an effect, each counted once for each set of "
            "types it runs at",
            syms[r->f->sym]);
    Fn *f = calloc(1, sizeof *f);
    f->b = r->f;
    f->nin = r->a;
    f->nout = r->b;
    memcpy(f->in, in, sizeof in);
    memcpy(f->out, ou, sizeof ou);
    fns = realloc(fns, sizeof *fns * (size_t)(nfns + 1));
    fns[nfns] = f;
    return nfns++;
}
/* What a while hands back is the stack after its last test, which can hold a list its turns do not.
 */
static int exit_holds(IR *r) { return holds_top(r->b, r->nres + count(r->b) - count(r->t)) >= 0; }
static void each_ir(IRs *l, void (*f)(IR *, void *), void *p) {
    for (int i = 0; i < l->n; i++) {
        IR *r = l->v[i];
        f(r, p);
        each_ir(&r->x, f, p);
        each_ir(&r->y, f, p);
        for (int k = 0; k < r->ncl; k++) each_ir(&r->cl[k], f, p);
    }
}
/* A number whose type nothing says, as in a loop over an empty list, is an int */
static void number(IR *r, void *p) {
    (void)p;
    if (r->k == IR_BIN || r->k == IR_UN) {
        int t = find(r->t);
        if (ty[t].k == T_VAR) ty[t].to = tint;
    }
}
static void resolve(IR *r, void *p) {
    (void)p;
    if (r->k == IR_CALL) {
        if (!r->f->body) {
            user_at = r->at;
            err("'%s has an effect but no body", syms[r->f->sym]);
        }
        r->t = instance(r);
    }
}
static void need(IR *r, void *p) {
    int *m = p, n = 0;
    if (r->k == IR_CALL) n = (int)r->i + fns[r->t]->stacks;
    else if (r->k == IR_PILE || r->k == IR_READ || r->k == IR_WRITE || r->k == IR_ARGS ||
             r->k == IR_EVENT || r->k == IR_TCP)
        n = r->a + 1;
    if (n > *m) *m = n;
}
/* The word i needs more stacks than there are: some word leads back to itself with a pile open, or
   a call lies too deep. Words that lead to each other are in one ring, which Tarjan's algorithm
   finds in one walk over the calls */
static int *met, *ring, *path, npath, nmet, visit(int f);
static void visit_call(IR *r, void *p) {
    int *low_ = p;
    if (r->k != IR_CALL || ring[r->t]) return;
    int l = met[r->t] ? met[r->t] : visit(r->t);
    if (l < *low_) *low_ = l;
}
static int visit(int f) {
    int l = met[f] = ++nmet, at = npath;
    path[npath++] = f;
    each_ir(&fns[f]->ir, visit_call, &l);
    if (l == met[f])
        while (npath > at) ring[path[--npath]] = f + 1;
    return l;
}
static void bad_call(IR *r, void *p) {
    int k = *(int *)p;
    if (r->k != IR_CALL || r->i <= 0 || ring[r->t] != ring[k]) return;
    user_at = r->at;
    err("'%s %s, so each call would need another stack. Pass the pile to it instead",
        syms[r->f->sym],
        r->t == k ? "calls itself while a pile is open here"
                  : "leads back here while a pile is open");
}
static void deep_call(IR *r, void *p) {
    (void)p;
    if (r->k == IR_CALL && r->i > 0 && r->i + fns[r->t]->stacks > LANES) {
        user_at = r->at;
        err("'%s takes %d stacks and %d are in use here, of the %d that there are. Each open pile "
            "takes one",
            syms[r->f->sym], fns[r->t]->stacks, (int)r->i, LANES);
    }
}
static void too_deep(int i) {
    met = calloc((size_t)nfns, sizeof *met);
    ring = calloc((size_t)nfns, sizeof *ring);
    path = calloc((size_t)nfns, sizeof *path);
    for (int k = 0; k < nfns; k++)
        if (!met[k]) visit(k);
    for (int k = 0; k < nfns; k++) each_ir(&fns[k]->ir, bad_call, &k);
    each_ir(&fns[i]->ir, deep_call, NULL);
}
/* What each word does to each pile: its own code first, then what the words it calls do to the
   piles they take. It is known only after the walk, since a loop's end can tell which pile a ref in
   it points into. NOTE: A pile that is viewed is never put or stored to, anywhere, so a list never
   changes. Alternative: refuse a change only while a view is still used. It takes a liveness check
   through every loop and word. */
static int carried, carry_in;
static void mark_pile(int id, int bits_, const char *w) {
    id = find(id);
    if (ty[id].k != ID_PILE && ty[id].k != ID_SIG) return;
    int *b = facts(carry_in, id), n = *b | bits_;
    if (n == *b) return;
    *b = n;
    carried = 1;
    if (n & VIEWED && n & CHANGED)
        err("%s: this pile is both viewed as a list and changed with put or store, and a list "
            "never changes. Use two piles, or read it with count and peek",
            w);
    if (n & MIXED && n & STORED)
        err("%s: a ref into this pile stands in one place with a ref into a finished list: in an "
            "if, a case, a container, a call or a later turn of a loop. From there on the checker "
            "can't tell them apart, and a list never changes. Keep the two apart, or keep an index",
            w);
}
static void carry(IR *r, void *p) {
    (void)p;
    user_at = r->at;
    if (r->k == IR_STORE) mark_pile(r->b, CHANGED | STORED, "store");
    if (r->k == IR_PUT) mark_pile(ty[find(r->b)].b, CHANGED, "put");
    if (r->k == IR_VIEW) mark_pile(ty[find(r->b)].b, VIEWED, "view");
    if (r->k == IR_CALL)
        for (int k = 0; k < r->nres; k++)
            mark_pile(r->cs[k], fns[r->t]->facts[k] & (VIEWED | CHANGED | MIXED | STORED),
                syms[r->f->sym]);
}
static U own_lanes(int t) {
    t = find(t);
    Ty x = ty[t];
    U m = 0;
    if (own(t)) return 0;
    if (x.k == T_SEQ && ty[find(x.b)].k == ID_PILE) return (U)1 << ty[find(x.b)].b;
    if (x.k == T_REC || x.k == T_TAG)
        for (int r = find(x.a); ty[r].k == R_EXT; r = find(ty[r].b)) m |= own_lanes(ty[r].a);
    return m;
}
/* Whether code stores a list or a ref into a pile made outside it: what the code made must then
   stay. A word with an effect gives back the pile it stores into, so a call of one shows that in
   its types. */
static int made(IRs *l, int id) {
    for (int i = 0; i < l->n; i++) {
        IR *r = l->v[i];
        if ((r->k == IR_PILE && find(r->b) == id) || made(&r->x, id) || made(&r->y, id)) return 1;
        for (int k = 0; k < r->ncl; k++)
            if (made(&r->cl[k], id)) return 1;
    }
    return 0;
}
static int keeps(IRs *in, IRs *l) {
    for (int i = 0; i < l->n; i++) {
        IR *r = l->v[i];
        if (r->k == IR_STORE && holds(r->t) && !made(in, find(r->b))) return 1;
        if (keeps(in, &r->x) || keeps(in, &r->y)) return 1;
        for (int k = 0; k < r->ncl; k++)
            if (keeps(in, &r->cl[k])) return 1;
    }
    return 0;
}
static U touched(IRs *l);
/* The stacks a body can give back when it ends. */
static U spare(IRs *x, IRs *y) { return keeps(x, x) || keeps(y, y) ? 0 : touched(x) | touched(y); }
/* Whether code always ends in fail: what it made then needs no release, as in the reason of a stop
 */
static int stops(IRs *l) {
    for (int i = 0; i < l->n; i++) {
        IR *r = l->v[i];
        if (r->k == IR_FAIL ||
            ((r->k == IR_SCOPE || r->k == IR_DIP || r->k == IR_BUILD) && stops(&r->x)))
            return 1;
    }
    return 0;
}
/* The stacks a run of code leaves more on, as a mask. A build raises its own piles' stacks when it
 * ends. */
static U touched(IRs *l) {
    U m = 0;
    if (stops(l)) return 0;
    for (int i = 0; i < l->n; i++) {
        IR *r = l->v[i];
        switch (r->k) {
        case IR_PILE:
        case IR_READ:
        case IR_WRITE:
        case IR_ARGS:
        case IR_EVENT:
        case IR_TCP: m |= (U)1 << r->a; break;
        case IR_CALL:
            if (!fns[r->t]->frees) m |= (((U)1 << fns[r->t]->stacks) - 1) << r->i;
            break;
        case IR_BUILD: m |= own_lanes(r->t); /* fall through */
        case IR_SCOPE:
        case IR_EACH:
        case IR_WHILE:
            if (holds_top(r->k == IR_WHILE   ? r->t
                          : r->k == IR_EACH  ? r->a
                          : r->k == IR_BUILD ? r->b
                                             : r->s1,
                    r->nres) >= 0 ||
                (r->k == IR_WHILE && exit_holds(r)) || keeps(&r->x, &r->x) || keeps(&r->y, &r->y))
                m |= touched(&r->x) | touched(&r->y);
            break;
        default:
            m |= touched(&r->x) | touched(&r->y);
            for (int k = 0; k < r->ncl; k++) m |= touched(&r->cl[k]);
        }
    }
    return m;
}

/* ---- code ----
   Every operand is a place in the running word's frame: the stack first, then its names. */
#define OPS(X) \
    X(MOVI) \
    X(MOV1) \
    X(MOV2) \
    X(MOVN) X(MOVG) X(SWAP1) X(SWAPN) X(STR) X(ADD) X(SUB) X(MUL) X(BAND) X(BOR) X(BXOR) X(SHL) \
        X(SHR) X(LT) X(DIV) X(MOD) X(FADD) X(FSUB) X(FMUL) X(FDIV) X(ATAN2) X(FLT) X(FGE) X(EQ) \
            X(ADDK) X(SUBK) X(MULK) X(BANDK) X(BORK) X(BXORK) X(SHLK) X(SHRK) X(LTK) X(DIVK) \
                X(MODK) X(EQK) X(ITOF) X(FTOI) X(SQRT) X(EXP) X(LOG) X(ITOB) X(EQB) X(EQS) X(EQT) \
                    X(JMP) X(JZ) X(JNLT) X(JNLTK) X(JNEQ) X(JNEQK) X(JNZ) X(JNTAG) X(SWITCH) \
                        X(EACHI) X(EACHN) X(EACHB) X(PILE) X(TOP) X(PUSH1) X(PUSHN) X(PUSHB) \
                            X(PUSHALL) X(POUR) X(POP) X(GET) X(GETB) X(SET) X(SLICE) X(REF) \
                                X(LOAD) X(LOADB) X(STORE) X(FPUSH) X(FPOP) X(FGET) X(FSET) \
                                    X(FEACH) X(TEXT) X(WRITE) X(READ) X(LS) X(STRFLT) X(UTF8) \
                                        X(READAT) X(ARGS) X(MILLIS) X(DATETIME) X(EVENT) X(FILL) \
                                            X(PLAY) X(QUEUED) X(TCP) X(FAIL) X(MARK) X(REWIND) \
                                                X(CALL) X(RET) X(HALT)
enum {
#define X(n) O_##n,
    OPS(X)
#undef X
};
/* for --profile: the words around each int of the code, as a place in within. 0 is the top of a
 * word with its own frame */
typedef struct {
    int up, sym;
} Within;
static Within *within;
static int nwithin = 1, cwithin, inside, *insides, profile;
static int *places, *code, ncode, ccode, *patch, npatch, cpatch;
static int ops[4], nops;
static int nloc, mx, cfn;
static struct {
    char *w;
    I n;
} *strs;
static int nstrs;
static void raw(int v) {
    if (ncode == ccode) {
        ccode = ccode ? 2 * ccode : 4096;
        code = realloc(code, sizeof(int) * (size_t)ccode);
        places = realloc(places, sizeof(int) * (size_t)ccode);
        insides = realloc(insides, sizeof(int) * (size_t)ccode);
    }
    places[ncode] = user_at;
    insides[ncode] = inside;
    code[ncode++] = v;
}
static void op(int o) {
    if (nops == 4) {
        memmove(ops, ops + 1, 3 * sizeof(int));
        nops = 3;
    }
    ops[nops++] = ncode;
    raw(o);
}
static void sl(int v) {
    if (v >= LOC) {
        if (npatch == cpatch)
            patch = realloc(patch, sizeof(int) * (size_t)(cpatch = cpatch ? 2 * cpatch : 1024));
        patch[npatch++] = ncode;
    }
    raw(v);
}
static void barrier(void) { nops = 0; }
static void undo(void) {
    ncode = ops[--nops];
    while (npatch && patch[npatch - 1] >= ncode) npatch--;
}
static int last(void) { return nops ? ops[nops - 1] : -1; }
static int local(int n) {
    int l = LOC + nloc;
    nloc += n;
    if (nloc > 1 << 28) err("the names here take more than %d words", 1 << 28);
    return l;
}
static void room(int n) {
    if (n >= LOC) err("the stack here is deeper than %d words", LOC);
    if (n > mx) mx = n;
}
/* Where the word at stack place s came from, if the last thing done was to copy it there. */
static int from(int s) {
    int l = last();
    if (l >= 0 && s < LOC && code[l] == O_MOV1 && code[l + 1] == s) {
        int v = code[l + 2];
        undo();
        return v;
    }
    return s;
}
static void mov(int d, int s, int n) {
    if (d == s || !n) return;
    if (n == 1) {
        op(O_MOV1);
        sl(d);
        sl(s);
    } else if (n == 2) {
        op(O_MOV2);
        sl(d);
        sl(s);
    } else {
        op(O_MOVN);
        sl(d);
        sl(s);
        raw(n);
    }
}
/* The same, when s is never read again. */
static void take(int d, int s, int n) {
    int l = last();
    if (n == 1 && d != s && l >= 0 && code[l + 1] == s &&
        (code[l] <= O_MOV1 || (code[l] >= O_ADD && code[l] <= O_ITOB))) {
        int o = code[l], len = ncode - l, b[8];
        memcpy(b, code + l, sizeof(int) * (size_t)len);
        undo();
        int was_at = user_at, was_in = inside, isk = o >= O_ADDK && o <= O_EQK;
        user_at = places[l];
        inside = insides[l];
        op(b[0]);
        sl(d);
        for (int i = 2; i < len; i++) {
            if (o == O_MOVI || (isk && i == 3)) raw(b[i]);
            else sl(b[i]);
        }
        user_at = was_at;
        inside = was_in;
        return;
    }
    mov(d, s, n);
}
static void movi(int d, I v) {
    op(O_MOVI);
    sl(d);
    raw((int)(uint32_t)(U)v);
    raw((int)(v >> 32));
}
static I imm(const int *p) { return (I)((U)(uint32_t)p[0] | (U)(uint32_t)p[1] << 32); }
static void binary(int o, int d) {
    int a = d, b = d + 1, l = last(), flip = 0;
    if (l >= 0 && code[l] == O_SWAP1 && code[l + 1] == a) {
        undo();
        flip = 1;
        l = last();
    }
    int kop = o <= O_MOD && o >= O_ADD ? O_ADDK + (o - O_ADD) : o == O_EQ ? O_EQK : -1;
    int comm = o == O_EQ || o == O_ADD || o == O_MUL || o == O_BAND || o == O_BOR || o == O_BXOR;
    if (kop >= 0 && (!flip || comm) && l >= 0 && code[l] == O_MOVI && code[l + 1] == b) {
        I k = imm(code + l + 2);
        if (k >= -2000000000 && k <= 2000000000) {
            undo();
            a = from(a);
            op(kop);
            sl(d);
            sl(a);
            raw((int)k);
            return;
        }
    }
    b = from(b);
    a = from(a);
    if (flip) {
        int t = a;
        a = b;
        b = t;
    }
    op(o);
    sl(d);
    sl(a);
    sl(b);
}
/* Jumps when the test on top is 0; gives the place that holds where to. */
static int jz(int s) {
    int l = last();
    if (l >= 0 && code[l + 1] == s) {
        int o = code[l], a = code[l + 2],
            b = o == O_LT || o == O_EQ || o == O_LTK || o == O_EQK ? code[l + 3] : 0;
        if (o == O_LT || o == O_EQ) {
            undo();
            op(o == O_LT ? O_JNLT : O_JNEQ);
            sl(a);
            sl(b);
            raw(0);
            return ncode - 1;
        }
        if (o == O_EQK && b == 0) {
            undo();
            a = from(a);
            op(O_JNZ);
            sl(a);
            raw(0);
            return ncode - 1;
        }
        if (o == O_LTK || o == O_EQK) {
            undo();
            op(o == O_LTK ? O_JNLTK : O_JNEQK);
            sl(a);
            raw(b);
            raw(0);
            return ncode - 1;
        }
    }
    s = from(s);
    op(O_JZ);
    sl(s);
    raw(0);
    return ncode - 1;
}
static void here(int p) {
    code[p] = ncode;
    barrier();
}
static int bits(U m) { return __builtin_popcountll(m); }
static int mark(U m) {
    if (!m) return 0;
    int l = local(bits(m));
    op(O_MARK);
    sl(l);
    raw((int)m);
    return l;
}
static void rewind_(U m, int l) {
    if (m) {
        op(O_REWIND);
        sl(l);
        raw((int)m);
    }
}
/* An element's words, or -1 for a byte: a list of bytes is packed, one address each. */
static int elems(int t) { return ty[find(t)].k == T_BYTE ? -1 : size(t); }
static void tops(int t, int at) {
    t = find(t);
    Ty x = ty[t];
    if (x.k == T_SEQ && ty[find(x.b)].k == ID_PILE) {
        op(O_TOP);
        raw(ty[find(x.b)].b);
        sl(at);
        raw(elems(x.a));
    } else if (x.k == T_REC) {
        Field f[256];
        int n = fields(x.a, f);
        for (int i = 0; i < n; i++) tops(f[i].t, at + f[i].o);
    } else if (x.k == T_TAG && ty[find(x.a)].k == R_EXT) tops(ty[find(x.a)].a, at + !lone(t));
}
static int room_for(int l) { return ty[find(ty[find(l)].b)].a; }
static void write_(IRs *l);
/* An edit's body that leaves the stack under the record alone runs above the record, which stays in
 * place. */
static int shift;
static int E(int s) { return end(s) + shift; }
/* Every field but one, from the record at st to its place in the record at q. A field's type may
 * change, and its name not, so both have one order */
static void others(int q, int st, Field *f, Field *g, int nf, int hit) {
    for (int i = 0; i < nf;) {
        if (i == hit) {
            i++;
            continue;
        }
        int j = i, n = 0;
        while (j < nf && j != hit) n += size(f[j++].t);
        mov(q + g[i].o, st + f[i].o, n);
        i = j;
    }
}
static void ir(IR *r, IR *nx, int *skip) {
    user_at = r->at;
    int o = E(r->s0), e = E(r->s1);
    room(o);
    room(e);
    switch (r->k) {
    case IR_CONST: movi(o, r->i); break;
    case IR_STR:
        strs = realloc(strs, sizeof *strs * (size_t)(nstrs + 1));
        strs[nstrs].w = r->w;
        strs[nstrs].n = r->i;
        op(O_STR);
        sl(o);
        raw(nstrs++);
        break;
    case IR_NAME: {
        int g = r->var->inst != cfn, s = r->var->slot, n = size(r->var->t);
        if (s < 0) err("a name of a loop's first turn is read in a later one: a bug in slap");
        if (nx && nx->k == IR_AT && ty[find(r->var->t)].k == T_REC) {
            Field f[256];
            int m = fields(ty[find(nx->t)].a, f);
            for (int i = 0; i < m; i++)
                if (f[i].s == nx->a) {
                    s += f[i].o;
                    n = size(f[i].t);
                }
            *skip = 1;
        }
        room(o + n);
        if (g) {
            if (n) {
                op(O_MOVG);
                sl(o);
                raw(s - LOC);
                raw(n);
            }
        } else mov(o, s, n);
        break;
    }
    case IR_LET: {
        int n = size(r->t);
        r->var->slot = local(n);
        take(r->var->slot, e, n);
        break;
    }
    case IR_SWAP: {
        int s = find(r->s0), b = size(ty[s].b), a = size(ty[find(ty[s].a)].b), q = o - a - b;
        if (!a || !b) break;
        if (a == 1 && b == 1) {
            op(O_SWAP1);
            sl(q);
            sl(q + 1);
        } else {
            op(O_SWAPN);
            sl(q);
            raw(a);
            raw(b);
        }
        break;
    }
    case IR_BIN: {
        static const int of_floats[] = {[B_ADD] = O_FADD,
            [B_SUB] = O_FSUB,
            [B_MUL] = O_FMUL,
            [B_LT] = O_FLT,
            [B_DIV] = O_FDIV,
            [B_GE] = O_FGE,
            [B_ATAN2] = O_ATAN2};
        if (ty[find(r->t)].k == T_FLT) binary(of_floats[r->a], e - 1);
        else if (r->a == B_GE) {
            binary(O_LT, e - 1);
            movi(e, 0);
            binary(O_EQ, e - 1);
        } else binary(O_ADD + r->a, e - 1);
        break;
    } /* a >= b is not a < b, but for a nan */
    case IR_UN: {
        if (r->a >= U_BTOI) break;
        if (r->a == U_NEG) {
            int flt = ty[find(r->t)].k == T_FLT;
            double m = -1;
            I k = -1;
            if (flt) memcpy(&k, &m, 8);
            room(e + 1);
            movi(e, k);
            binary(flt ? O_FMUL : O_MUL, e - 1);
            break;
        }
        int a = from(e - 1);
        op(O_ITOF + (r->a - U_ITOF));
        sl(e - 1);
        sl(a);
        break;
    }
    case IR_EQ: {
        int t = find(r->t), n = size(t);
        if (ty[t].k == T_INT || ty[t].k == T_BOOL || ty[t].k == T_SYM || ty[t].k == T_BYTE)
            binary(O_EQ, e - 1);
        else if (!n) movi(e - 1, 1);
        else {
            op(fixed_(t) ? O_EQT
                : ty[t].k == T_SEQ && size(ty[t].a) == 1 &&
                        (ty[find(ty[t].a)].k == T_INT || ty[find(ty[t].a)].k == T_BOOL ||
                            ty[find(ty[t].a)].k == T_SYM)
                    ? O_EQS
                : ty[t].k == T_SEQ && elems(ty[t].a) < 0 ? O_EQB
                                                         : O_EQT);
            sl(e - 1);
            sl(e - 1);
            sl(e - 1 + n);
            raw(t);
        }
        break;
    }
    case IR_IF: {
        int c = E(r->a), p = jz(c);
        barrier();
        write_(&r->x);
        if (!r->y.n) {
            here(p);
            break;
        }
        op(O_JMP);
        raw(0);
        int q = ncode - 1;
        here(p);
        write_(&r->y);
        here(q);
        break;
    }
    case IR_WHILE: {
        U m = 0;
        if (holds_top(r->t, r->nres) < 0) m = spare(&r->x, &r->y);
        int k = mark(m);
        op(O_JMP);
        raw(0);
        int q = ncode - 1;
        barrier();
        int top = ncode;
        write_(&r->y);
        rewind_(m, k);
        here(q);
        barrier();
        write_(&r->x);
        int p = jz(E(r->b));
        /* the test sits below the body, so a turn costs one jump */ op(O_JMP);
        raw(top);
        here(p);
        if (!exit_holds(r)) rewind_(m, k);
        barrier();
        break;
    }
    case IR_EACH: {
        int n = size(r->t), c = E(r->a);
        if (fixed_((int)r->i)) {
            int z = 1 + n * room_for((int)r->i), st = local(1 + z);
            mov(st + 1, c, z);
            movi(st, 0);
            U m = holds_top(r->a, r->nres) < 0 ? spare(&r->x, &r->y) : 0;
            int k = mark(m);
            barrier();
            int top = ncode;
            op(O_FEACH);
            sl(st);
            sl(c);
            raw(n);
            raw(0);
            int p = ncode - 1;
            barrier();
            room(c + n);
            write_(&r->x);
            rewind_(m, k);
            op(O_JMP);
            raw(top);
            here(p);
            break;
        }
        /* xs (push) each is one block copy: the pile lies right under the list */
        if (r->x.n == 1 && r->x.v[0]->k == IR_PUSH && !fixed_(r->x.v[0]->b)) {
            op(O_PUSHALL);
            sl(c - 2);
            sl(c);
            raw(elems(r->t));
            break;
        }
        int st = local(2);
        U m = holds_top(r->a, r->nres) < 0 ? spare(&r->x, &r->y) : 0;
        int k = mark(m);
        op(O_EACHI);
        sl(st);
        sl(c);
        barrier();
        int top = ncode;
        op(elems(r->t) < 0 ? O_EACHB : O_EACHN);
        sl(st);
        sl(c);
        raw(n);
        raw(0);
        int p = ncode - 1;
        barrier();
        room(c + n);
        write_(&r->x);
        rewind_(m, k);
        op(O_JMP);
        raw(top);
        here(p);
        break;
    }
    case IR_DIP: {
        int n = size(r->a), c = o - n, st = local(n);
        take(st, c, n);
        write_(&r->x);
        mov(E(r->b), st, n);
        break;
    }
    case IR_EDIT: {
        int z = size(r->t), c = o - z;
        Field f[256], g[256];
        int nf = fields(ty[find(r->t)].a, f), t1 = find(r->s1),
            ng = fields(ty[find(ty[t1].b)].a, g);
        int hit = -1, h2 = -1;
        for (int i = 0; i < nf; i++)
            if (f[i].s == r->i) hit = i;
        for (int i = 0; i < ng; i++)
            if (g[i].s == r->i) h2 = i;
        int q = E(ty[t1].a), fz = size(f[hit].t), gz = size(g[h2].t);
        if (!r->nres && fz == gz) {
            int m = q - c;
            room(o + fz);
            mov(o, c + f[hit].o, fz);
            shift += z;
            write_(&r->x);
            shift -= z;
            take(c + f[hit].o, q + z, fz);
            if (m) {
                if (nx && nx->k == IR_SWAP && size(ty[find(ty[t1].a)].b) == m && z) *skip = 1;
                else {
                    op(O_SWAPN);
                    sl(c);
                    raw(z);
                    raw(m);
                }
            }
            break;
        }
        int st = local(z);
        mov(st, c, z);
        mov(c, c + f[hit].o, fz);
        write_(&r->x);
        room(q + z + gz);
        mov(q + g[h2].o, q, gz);
        others(q, st, f, g, nf, hit);
        break;
    }
    case IR_FIELD: {
        int z = size(r->t), v = ty[find(r->s0)].b, vz = size(v), c = o - z - vz;
        Field f[256], g[256];
        int nf = fields(ty[find(r->t)].a, f), hit = 0;
        fields(ty[find(ty[find(r->s1)].b)].a, g);
        while (g[hit].s != r->i) hit++;
        if (r->a) {
            if (hit == nf) break;
            int st = local(z + vz);
            mov(st, c, z + vz);
            mov(c + g[hit].o, st + z, vz);
            for (int i = hit; i < nf; i++) mov(c + g[i + 1].o, st + f[i].o, size(f[i].t));
            break;
        } /* the fields before the new one stay */
        if (size(f[hit].t) == vz) {
            take(c + f[hit].o, c + z, vz);
            break;
        }
        int st = local(z + vz);
        mov(st, c, z + vz);
        mov(c + g[hit].o, st + z, vz);
        others(c, st, f, g, nf, hit);
        break;
    }
    case IR_AT: {
        int z = size(r->t), c = o - z;
        Field f[256];
        int n = fields(ty[find(r->t)].a, f);
        for (int i = 0; i < n; i++)
            if (f[i].s == r->a) mov(c, c + f[i].o, size(f[i].t));
        break;
    }
    case IR_REC: room(E(r->a)); break;
    case IR_TAG: {
        if (lone(ty[find(r->s1)].b)) break;
        int n = size(ty[find(r->s0)].b);
        room(o + 1);
        mov(o - n + 1, o - n, n);
        movi(o - n, r->a);
        break;
    }
    case IR_CASE: {
        if (lone(r->t)) {
            int k = 0, s = ty[find(ty[find(r->t)].a)].sym;
            while (k < r->ncl - 1 && r->cs[2 * k] != s) k++;
            write_(&r->cl[k]);
            break;
        }
        int z = size(r->t), c = o - z, nc = r->ncl, *q = calloc((size_t)nc, sizeof(int)), nq = 0,
            lo = r->cs[0], hi = lo, any = sym("_"), tab = 0;
        for (int i = 0; i < nc; i++)
            if (r->cs[2 * i] != any) {
                if (r->cs[2 * i] < lo) lo = r->cs[2 * i];
                if (r->cs[2 * i] > hi) hi = r->cs[2 * i];
            }
        if (nc > 4 && hi - lo < 16 * nc) {
            op(O_SWITCH);
            sl(c);
            raw(lo);
            raw(hi - lo + 1);
            tab = ncode;
            for (int i = lo; i <= hi + 1; i++) raw(-1);
            barrier();
        }
        for (int i = 0; i < nc; i++) {
            int p = -1, n = E(r->cs[2 * i + 1]) - c, last_ = i == nc - 1;
            if (tab) {
                for (int k = 0; k <= hi - lo + 1; k++)
                    if (code[tab + k] < 0 && (last_ || lo + k == r->cs[2 * i]))
                        code[tab + k] = ncode;
            } else if (!last_) {
                op(O_JNTAG);
                sl(c);
                raw(r->cs[2 * i]);
                raw(0);
                p = ncode - 1;
                barrier();
            }
            mov(c, c + 1, n);
            write_(&r->cl[i]);
            if (!last_) {
                op(O_JMP);
                raw(0);
                q[nq++] = ncode - 1;
                barrier();
                if (p >= 0) here(p);
            }
        }
        while (nq) here(q[--nq]);
        barrier();
        break;
    }
    case IR_LIST: {
        int n = E(r->a) - o;
        room(o + n + 1);
        mov(o + 1, o, n);
        movi(o, r->b);
        barrier();
        break;
    }
    case IR_PILE:
        op(O_PILE);
        raw(r->a);
        sl(o);
        break;
    case IR_BUILD: {
        U m = holds_top(r->b, r->nres) < 0 ? spare(&r->x, &r->y) : 0;
        int k = mark(m);
        write_(&r->x);
        rewind_(m, k);
        tops(r->t, E(r->b) - size(r->t));
        break;
    }
    case IR_PUSH: {
        int n = size(r->t), h = e - 2;
        if (fixed_(r->b)) {
            op(O_FPUSH);
            sl(o - n - size(r->b));
            sl(o - n);
            raw(n);
            raw(room_for(r->b));
            barrier();
        } else if (n == 1) {
            int v = from(o - 1);
            op(elems(r->t) < 0 ? O_PUSHB : O_PUSH1);
            sl(h);
            sl(v);
        } else {
            op(O_PUSHN);
            sl(h);
            sl(h + 2);
            raw(n);
        }
        break;
    }
    case IR_POP:
        if (fixed_(r->b)) {
            op(O_FPOP);
            sl(o - size(r->b));
            sl(o);
            raw(size(r->t));
            barrier();
        } else {
            op(O_POP);
            sl(o - 2);
            raw(elems(r->t));
        }
        break;
    case IR_PEEK:
        if (fixed_(r->b)) {
            op(O_FGET);
            sl(o - 1 - size(r->b));
            sl(o - 1);
            raw(size(r->t));
            barrier();
        } else {
            int i = from(o - 1);
            op(elems(r->t) < 0 ? O_GETB : O_GET);
            sl(o - 3);
            sl(i);
            raw(size(r->t));
        }
        break;
    case IR_PUT: {
        int n = size(r->t);
        if (fixed_(r->b)) {
            op(O_FSET);
            sl(o - 1 - n - size(r->b));
            sl(o - 1 - n);
            raw(n);
            barrier();
        } else {
            op(O_SET);
            sl(o - n - 3);
            raw(elems(r->t));
        }
        break;
    }
    case IR_EMPTY: movi(fixed_(r->b) ? o - size(r->b) : o - 1, 0); break;
    case IR_COUNT: mov(o, fixed_(r->b) ? o - size(r->b) : o - 1, 1); break;
    case IR_SLOTS:
        movi(o, 0);
        barrier();
        break;
    case IR_VIEW: mov(o, o - 2, 2); break;
    case IR_POUR:
        op(O_POUR);
        sl(o - 6);
        raw(elems(r->t));
        break;
    case IR_REF:
        op(O_REF);
        sl(o - 3);
        raw(elems(r->t));
        barrier();
        break;
    case IR_LOAD: {
        int n = size(r->t), at = 0;
        if (nx && nx->k == IR_AT && ty[find(r->t)].k == T_REC) {
            Field f[256];
            int m = fields(ty[find(r->t)].a, f);
            for (int i = 0; i < m; i++)
                if (f[i].s == nx->a) {
                    at = f[i].o;
                    n = size(f[i].t);
                }
            *skip = 1;
        }
        room(o - 1 + n);
        op(elems(r->t) < 0 ? O_LOADB : O_LOAD);
        sl(o - 1);
        raw(at);
        raw(n);
        barrier();
        break;
    }
    case IR_STORE: {
        int n = size(r->t);
        op(O_STORE);
        sl(o - n - 1);
        raw(elems(r->t));
        barrier();
        break;
    }
    case IR_SLICE:
        op(O_SLICE);
        sl(o - 4);
        raw(elems(r->t));
        break;
    case IR_WRITE:
        op(O_WRITE);
        raw(r->a);
        sl(e - 3);
        break;
    case IR_READ: {
        int p = (int)r->i;
        if (p == P_SHOW) {
            op(O_TEXT);
            raw(r->a);
            sl(e - 2);
            raw(r->t);
            break;
        }
        op(p == P_LS        ? O_LS
            : p == P_STRFLT ? O_STRFLT
            : p == P_UTF8   ? O_UTF8
            : p == P_READAT ? O_READAT
                            : O_READ);
        raw(r->a);
        sl(p == P_STRFLT || p == P_UTF8 ? o - 2 : e - 3);
        break;
    }
    case IR_ARGS:
        op(O_ARGS);
        raw(r->a);
        sl(o);
        break;
    case IR_MILLIS:
        op(O_MILLIS);
        sl(o);
        break;
    case IR_EVENT:
        op(O_EVENT);
        raw(r->a);
        sl(o);
        break;
    case IR_TCP: {
        int in = (int)r->i == P_CONNECT || (int)r->i == P_TLS || (int)r->i == P_SEND ? 3
                 : (int)r->i == P_RECV                                               ? 2
                                                                                     : 1;
        op(O_TCP);
        raw(r->a);
        sl(o - in);
        raw((int)r->i);
        break;
    }
    case IR_FILL:
        op(O_FILL);
        sl(e);
        break;
    case IR_PLAY:
        op(O_PLAY);
        sl(e);
        break;
    case IR_QUEUED:
        op(O_QUEUED);
        sl(o);
        break;
    case IR_DATETIME: {
        int day = r->i == P_CALENDAR;
        op(O_DATETIME);
        sl(day ? o - 3 : o);
        raw(r->t);
        raw(day);
        break;
    }
    case IR_FAIL:
        op(O_FAIL);
        sl(o - 2);
        raw(!is_text(r->t));
        break; /* what the list holds may be settled only now */
    case IR_SCOPE: {
        U m = holds_top(r->s1, r->nres) < 0 ? spare(&r->x, &r->y) : 0;
        int k = mark(m);
        write_(&r->x);
        rewind_(m, k);
        break;
    }
    case IR_CALL: {
        int n = 0;
        Fn *f = fns[r->t];
        for (int i = 0; i < f->nin; i++) n += size(f->in[i]);
        op(O_CALL);
        raw(r->t);
        sl(o - n);
        raw((int)r->i);
        raw(cfn);
        barrier();
        break;
    }
    }
    if (r->k == IR_REC) {
        int s = find(r->a), t = find(ty[find(r->s1)].b), top = E(r->a);
        Field f[256];
        int n = fields(ty[t].a, f), at[256], z[256], ok = 1;
        for (int i = r->b; i--; s = find(ty[s].a)) {
            z[i] = size(ty[s].b);
            at[i] = E(s) - z[i];
        }
        for (int i = 0; i < r->b; i++)
            for (int j = 0; j < n; j++)
                if (f[j].s == r->cs[i] && f[j].o != at[i] - o) ok = 0;
        if (!ok) {
            int st = local(top - o);
            mov(st, o, top - o);
            for (int i = 0; i < r->b; i++)
                for (int j = 0; j < n; j++)
                    if (f[j].s == r->cs[i]) mov(o + f[j].o, st + at[i] - o, z[i]);
        }
    }
}
/* a name is a place of its own only when it copies more than a list's two words */
static void write_(IRs *l) {
    for (int i = 0; i < l->n; i++) {
        int skip = 0, up = inside;
        IR *r = l->v[i];
        if (profile && r->who && (r->k != IR_NAME || size(ty[find(r->s1)].b) > 2)) {
            if (nwithin >= cwithin)
                within = realloc(within, sizeof *within * (size_t)(cwithin = 2 * cwithin + 1024));
            within[inside = nwithin++] = (Within){up, r->who};
        }
        ir(r, i + 1 < l->n ? l->v[i + 1] : NULL, &skip);
        inside = up;
        i += skip;
    }
}
#define SHELL_ROOM (1 << 20)
static void write_fn(Fn *f, int id) {
    cfn = id;
    npatch = 0;
    if (id || !shell_) nloc = mx = 0;
    else mx = SHELL_ROOM;
    barrier();
    f->start = ncode;
    U m = f->frees ? touched(&f->ir) : 0;
    int k = mark(m);
    write_(&f->ir);
    rewind_(m, k);
    op(id ? O_RET : O_HALT);
    room(end(f->s0));
    room(end(f->s1));
    if (!id && shell_ && mx > SHELL_ROOM)
        err("a line of the shell has room for %d words of values, and this one needs %d",
            SHELL_ROOM, mx);
    for (int i = 0; i < npatch; i++)
        if (code[patch[i]] >= LOC) code[patch[i]] += mx - LOC;
    f->frame = mx + nloc;
    f->win = end(f->s0);
    f->wout = end(f->s1);
}

/* ---- running ---- */
/* NOTE: A browser has no guard pages, so there each push checks its room, and a stack takes 64 MB:
   32 of them must fit in 4 GB of addresses. Alternative: 64-bit wasm, which not every browser runs.
 */
#ifdef __EMSCRIPTEN__
#define LANE_MB 64
#define GUARD 0
#define ROOM(to, n) \
    do { \
        if ((size_t)(n) + 8 > room_at((char *)(to))) at_pc = pc, full(); \
    } while (0)
#else
#define LANE_MB 512
#define GUARD ((size_t)1 << 20)
#define ROOM(to, n)
#endif
#define LANE_BYTES ((size_t)LANE_MB << 20)
#define STACK_WORDS ((size_t)8 << 20)
static char *lanes;
static I *stack;
static char **top_, **high_;
static int gargc;
static char **gargv;
static size_t room_at(const char *to) {
    return LANE_BYTES - (size_t)(to - lanes) % (LANE_BYTES + GUARD);
} /* the bytes left on the stack that this address lies on */
static int *at_pc; /* the instruction that may fail */
static void die(const char *f, ...) {
    int at = places[at_pc - code];
    va_list a;
    va_start(a, f);
    head(at);
    vfprintf(stderr, f, a);
    fputc('\n', stderr);
    va_end(a);
    point(at);
    exit(1);
}
static void full(void) {
    die("out of memory: one stack passed %d MB. A loop may be keeping what each turn makes; --show "
        "lists those",
        LANE_MB);
}
/* NOTE: The reader, the checker, print and eq recurse on the C stack, and one handler reports when
   it runs out. Alternative: a depth limit in each. It needs a number for each, and refuses a deep
   value that would fit. */
#ifndef __EMSCRIPTEN__
static char *cstack; /* an address in main's frame */
static void on_fault(int s, siginfo_t *i, void *u) {
    (void)s;
    (void)u;
    char *a = i->si_addr, m[200];
    fflush(stdout);
    if (lanes && a >= lanes && a < lanes + LANES * (LANE_BYTES + GUARD))
        snprintf(m, sizeof m,
            "-- out of memory: one stack passed %d MB. A loop may be keeping what each turn makes; "
            "--show lists those\n",
            LANE_MB);
    else if (a < cstack && cstack - a < 64 << 20)
        snprintf(m, sizeof m,
            "-- %s: this is nested too deep: a value to print or compare, a type, or a case or an "
            "if inside others\n",
            place(at_pc ? places[at_pc - code] : user_at));
    else snprintf(m, sizeof m, "-- a bad memory address: a bug in slap\n");
    if (write(2, m, strlen(m)) < 0) _exit(2);
    _exit(1);
}
/* macOS gives a forked process no second stack, so the shell calls this after each fork */
static void catch_faults(void) {
    static char alt[1 << 17];
    sigaltstack(&(stack_t){.ss_sp = alt, .ss_size = sizeof alt}, NULL);
    struct sigaction sa = {0};
    sa.sa_sigaction = on_fault;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGBUS, &sa, NULL);
}
#endif

/* ---- files ---- */
#define LINK_HOPS_MAX 40 /* Linux's own limit on symlinks met while resolving one path */
/* As fopen "wb" writes: in place, so a failure leaves a short file. Returns 0, or -1 with errno
 * set. */
static int write_in_place(const char *path, const unsigned char *buf, int len) {
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    errno = 0;
    int bad = (int)fwrite(buf, 1, len, f) != len;
    bad |= fclose(f) != 0;
    /* C does not require fwrite or fclose to set errno */
    if (bad && !errno) errno = EIO;
    return bad ? -1 : 0;
}
static mode_t file_umask(void) {
    mode_t m = umask(0);
    umask(m);
    return m;
}
/* write replaces a regular file whole: the bytes go to a hidden temp file in its directory, which
   is renamed over it, so a crash, a full disk or a size limit leaves the old file. A symlink
   resolves to its target, so the link stays, and a dangling one creates its target. The replacement
   keeps the mode and group. Where it could not match the old file (another owner, a second hard
   link, a directory the user may not write, a group or mode the filesystem refuses) or the temp
   path passes PATH_MAX, the write goes in place, as it does for a device, a FIFO or a directory.
   Returns 0, or -1 with errno set. */
static int write_atomic(const char *path, const unsigned char *buf, int len) {
    char *target = strdup(path), *tmp = NULL, link[PATH_MAX];
    struct stat st;
    int exists = 1, fd = -1, er = 0;
    if (!target) die("write: out of memory for the path %s", path);
    for (int hops = 0;; hops++) {
        if (lstat(target, &st) < 0) {
            if (errno != ENOENT) {
                er = errno;
                goto fail;
            }
            exists = 0;
            break;
        }
        if (!S_ISLNK(st.st_mode)) break;
        if (hops == LINK_HOPS_MAX) {
            er = ELOOP;
            goto fail;
        }
        ssize_t n = readlink(target, link, sizeof link - 1);
        if (n < 0 || n == (ssize_t)sizeof link - 1) {
            er = n < 0 ? errno : ENAMETOOLONG;
            goto fail;
        }
        link[n] = 0;
        char *slash = strrchr(target, '/');
        size_t dl = link[0] == '/' || !slash ? 0 : (size_t)(slash - target) + 1;
        char *next = malloc(dl + (size_t)n + 1);
        if (!next) die("write: out of memory resolving the symlink %s", target);
        memcpy(next, target, dl);
        memcpy(next + dl, link, (size_t)n + 1);
        free(target);
        target = next;
    }
    if (exists && (!S_ISREG(st.st_mode) || st.st_nlink > 1 || st.st_uid != geteuid()))
        goto in_place;
    /* rename needs only the directory's permission: a file the user may not write stays as it is.
     */
    if (exists && access(target, W_OK)) {
        er = errno;
        goto fail;
    }
    char *slash = strrchr(target, '/');
    size_t dl = slash ? (size_t)(slash - target) + 1 : 0;
    if (!(tmp = malloc(dl + 12))) die("write: out of memory for a temp name beside %s", target);
    memcpy(tmp, target, dl);
    memcpy(tmp + dl, ".slapXXXXXX", 12);
    /* A directory the user may not write, or a temp path past PATH_MAX: in place still works, or
     * gives the reason. */
    if ((fd = mkstemp(tmp)) < 0) {
        er = errno;
        free(tmp);
        tmp = NULL;
        if (er == EACCES || er == EPERM || er == ENAMETOOLONG) goto in_place;
        goto fail;
    }
    if (fchmod(fd, exists ? st.st_mode & 0777 : 0666 & ~file_umask()) ||
        (exists && fchown(fd, (uid_t)-1, st.st_gid))) {
        er = errno;
        if (exists) {
            close(fd);
            unlink(tmp);
            free(tmp);
            goto in_place;
        }
        goto fail;
    }
    for (int off = 0; off < len;) {
        ssize_t w = write(fd, buf + off, (size_t)(len - off));
        if (w < 0 && errno != EINTR) {
            er = errno;
            goto fail;
        }
        if (w > 0) off += (int)w;
    }
    /* Data first, then the name. On macOS fsync leaves the drive's cache, so a power loss there can
     * still lose the write. */
    if (fsync(fd)) {
        er = errno;
        goto fail;
    }
    int closed = close(fd);
    fd = -1;
    if (closed) {
        er = errno;
        goto fail;
    }
    if (rename(tmp, target)) {
        er = errno;
        goto fail;
    }
    free(tmp);
    free(target);
    return 0;
in_place:
    free(target);
    return write_in_place(path, buf, len);
fail:
    if (fd >= 0) close(fd);
    if (tmp) unlink(tmp);
    free(tmp);
    free(target);
    errno = er;
    return -1;
}
/* A path as C takes it, or NULL with *why set. read and write give NULL, or "path: reason" when
 * they fail. */
static const char *path_why(const char *name, size_t n) {
    static char *why;
    const char *r = strerror(errno ? errno : EIO);
    why = realloc(why, n + strlen(r) + 3);
    if (!why) die("out of memory for a path of %zu bytes", n);
    memcpy(why, name, n);
    strcpy(why + n, ": ");
    strcat(why, r);
    return why;
}
static const char *c_path(const char *path, I n, const char **why) {
    static char name[PATH_MAX];
    if (memchr(path, 0, (size_t)n)) {
        *why = "the path holds a NUL byte";
        return NULL;
    }
    if (n >= PATH_MAX) {
        errno = ENAMETOOLONG;
        *why = path_why(path, (size_t)n);
        return NULL;
    }
    memcpy(name, path, (size_t)n);
    name[n] = 0;
    return name;
}
/* NOTE: A file takes at most half of a stack, and read says 'no to a longer one, so a program can
   hold what it read once more. Alternative: fill the stack, and end the program past it. One
   request for a large file then ends a server. read wants all of a file, and read-at count bytes of
   it from a place on */
static const char *read_file(
    const char *path, I len, int all, I from, I count, char *to, size_t room, size_t *n) {
    size_t most = LANE_BYTES / 2, got;
    if (all) {
        from = 0;
        count = (I)most + 1;
    }
    if (from < 0 || count < 0 || count > (I)most + all)
        die("read-at: expected a place of 0 or more and 0 to %zu bytes, got place %lld and %lld "
            "bytes",
            most, (long long)from, (long long)count);
    const char *why = NULL, *name = c_path(path, len, &why);
    if (!name) return why;
    FILE *f = fopen(name, "rb");
    if (!f) return path_why(name, (size_t)len);
    struct stat st;
    off_t size = !fstat(fileno(f), &st) && S_ISREG(st.st_mode) ? st.st_size : 0;
    *n = 0;
    errno = 0;
    if (all && size > (off_t)most) errno = EFBIG;
    else if (!all && (setvbuf(f, NULL, _IONBF, 0), fseeko(f, (off_t)from, SEEK_SET)) &&
             (from || errno != ESPIPE)) {
        why = path_why(name, (size_t)len);
        fclose(f);
        return why;
    } else {
        errno = 0;
        size_t upto = (size_t)count < room ? (size_t)count : room;
        while (*n < upto && (got = fread(to + *n, 1, upto - *n < 65536 ? upto - *n : 65536, f)) > 0)
            *n += got;
        if (all && *n > most) errno = EFBIG;
        else if (*n == room && (size_t)count > room)
            die("%s: %s holds %zu bytes or more, and its stack has room for no more",
                all ? "read" : "read-at", name, room);
    }
    if (errno == EFBIG || ferror(f)) why = path_why(name, (size_t)len);
    fclose(f);
    return why;
}
/* The names in a directory, as a list of texts whose bytes lie before it, in the order that the
 * system gives them. */
static const char *list_dir(const char *path, I len, char **to, I *n) {
    const char *why = NULL, *name = c_path(path, len, &why);
    if (!name) return why;
    DIR *d = opendir(name);
    if (!d) return path_why(name, strlen(name));
    char *p = *to;
    size_t room = room_at(p), used = 0;
    *n = 0;
    /* readdir returns NULL at the end and on an error, and only an error sets errno. Each name goes
     * down with its NUL, so a second walk finds them */
    for (struct dirent *e; errno = 0, (e = readdir(d));) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        size_t k = strlen(e->d_name) + 1;
        if (used + k + 16 * (size_t)(*n + 1) + 8 > room)
            die("ls: %s holds %lld names or more, and its stack has room for no more", name,
                (long long)*n);
        memcpy(p + used, e->d_name, k);
        used += k;
        ++*n;
    }
    int er = errno;
    closedir(d);
    if (er) {
        errno = er;
        return path_why(name, strlen(name));
    }
    I *list = (I *)(((U)(p + used) + 7) & ~(U)7);
    for (I i = 0; i < *n; i++) {
        size_t k = strlen(p);
        list[2 * i] = (I)p;
        list[2 * i + 1] = (I)k;
        p += k + 1;
    }
    *to = (char *)list;
    return NULL;
}
/* Why stdout first failed, or 0: ferror stays set, and errno moves on. */
static int out_failed(void) {
    static int why;
    if (!why && ferror(stdout)) why = errno ? errno : EIO;
    return why;
}
/* --show writes to stdout too, and shares its buffer with write, so their texts keep their order.
   NOTE: write empties the buffer each time, so that it can say whether the text went out.
   Alternative: empty it at the end. Many small writes are then 30 times as fast, but a program that
   runs for days learns at its end that the disk was full. */
static const char *write_file(const char *path, I n, const unsigned char *buf, size_t len) {
    const char *why = NULL, *name = c_path(path, n, &why);
    if (!name) return why;
    FILE *std = !strcmp(name, "/dev/stdout")   ? stdout
                : !strcmp(name, "/dev/stderr") ? stderr
                                               : NULL;
    errno = 0;
    if (std == stderr) {
        fflush(stdout);
        out_failed();
    }
    if (std == stdout) {
        errno = 0;
        fwrite(buf, 1, len, std);
        fflush(std);
        errno = out_failed();
        return errno ? path_why(name, strlen(name)) : NULL;
    }
    return (std ? fwrite(buf, 1, len, std) == len && !fflush(std)
                : !write_atomic(name, buf, (int)len))
               ? NULL
               : path_why(name, strlen(name));
}

#ifndef __EMSCRIPTEN__
/* ---- sockets ---- */
/* A peer that hangs up must make send return 'no, not raise SIGPIPE. macOS
   has no MSG_NOSIGNAL, and Linux has no SO_NOSIGPIPE. */
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
/* recv on a connected socket gives up on a silent peer after 30 s; a listening socket must not
 * (accept waits for clients). Returns -1 with errno set when an option fails. */
static int sock_setup(int fd) {
    struct timeval tv = {30, 0};
    /* send polls on its own, but OpenSSL's writes inside recv and close block. */
    if (setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv) < 0) return -1;
#ifdef SO_NOSIGPIPE
    int one = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one)) < 0) return -1;
#endif
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv) < 0) return -1;
    return 0;
}
static long ms_left(struct timespec t0, long ms) {
    struct timespec t1;
    clock_gettime(CLOCK_MONOTONIC, &t1);
    return ms - ((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000);
}
/* Waits until fd can be read or written, or until ms after t0, which gives 0. A signal, such as the
 * profile's timer, doesn't end the wait */
static int wait_for(int fd, short want, struct timespec t0, long ms) {
    for (;;) {
        long left = ms_left(t0, ms);
        struct pollfd p = {fd, want, 0};
        int r = left > 0 ? poll(&p, 1, (int)left) : 0;
        if (r >= 0 || errno != EINTR) return r;
    }
}
/* A non-blocking connect that waits at most ms; errno is ETIMEDOUT on expiry. */
static int connect_bounded(int fd, const struct sockaddr *sa, socklen_t sl, int ms) {
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) < 0) return -1;
    if (connect(fd, sa, sl) < 0) {
        if (errno != EINPROGRESS) return -1;
        struct timespec t0;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        int r = wait_for(fd, POLLOUT, t0, ms);
        if (r < 0) return -1;
        if (r == 0) {
            errno = ETIMEDOUT;
            return -1;
        }
        int so = 0;
        socklen_t l = sizeof so;
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so, &l) < 0) return -1;
        if (so) {
            errno = so;
            return -1;
        }
    }
    return fcntl(fd, F_SETFL, fl);
}
static void port_ok(const char *who, I port) {
    if (port < 0 || port > 65535) die("%s: port %lld is outside 0-65535", who, (long long)port);
}
/* A connected socket, or -1 with msg set. connect and connect-tls share it; who names the word. */
static int tcp_open(const char *who, const char *text, I hlen, I port, struct timespec t0,
    char host[256], char *msg, size_t cap) {
    port_ok(who, port);
    if (hlen > 255 || memchr(text, 0, (size_t)hlen)) {
        snprintf(msg, cap, "%s: a host name has at most 255 bytes and no NUL byte", who);
        return -1;
    }
    memcpy(host, text, (size_t)hlen);
    host[hlen] = 0;
    struct addrinfo hints = {0}, *res;
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    char ps[16];
    snprintf(ps, sizeof(ps), "%lld", (long long)port);
    int err = getaddrinfo(host, ps, &hints, &res);
    if (err) {
        snprintf(msg, cap, "%s: cannot resolve %s: %s", who, host, gai_strerror(err));
        return -1;
    }
    /* One 10 s deadline from t0 covers every address. getaddrinfo waits as long as the system
     * resolver does. */
    int fd = -1, last = 0;
    for (struct addrinfo *a = res; a && fd < 0; a = a->ai_next) {
        long left = ms_left(t0, 10000);
        if (left <= 0) {
            last = ETIMEDOUT;
            break;
        }
        fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (fd < 0) {
            last = errno;
            continue;
        }
        if (connect_bounded(fd, a->ai_addr, a->ai_addrlen, (int)left) < 0 || sock_setup(fd) < 0) {
            last = errno;
            close(fd);
            fd = -1;
        }
    }
    freeaddrinfo(res);
    if (fd < 0) {
        if (last == ETIMEDOUT) snprintf(msg, cap, "%s: %s:%s timed out after 10 s", who, host, ps);
        else snprintf(msg, cap, "%s: cannot connect to %s:%s: %s", who, host, ps, strerror(last));
    }
    return fd;
}
static I tcp_connect(const char *text, I hlen, I port, const char **why) {
    static char msg[512];
    char host[256];
    struct timespec t0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    int fd = tcp_open("connect", text, hlen, port, t0, host, msg, sizeof msg);
    if (fd < 0) *why = msg;
    return fd;
}
/* The TLS session of each socket connect-tls made, by fd; NULL for a plain socket. */
static SSL **tls_of;
static int tls_cap;
static SSL_CTX *tls_ctx;
static SSL *tls_get(int fd) { return fd < tls_cap ? tls_of[fd] : NULL; }
/* OpenSSL sends with write(2), which raises SIGPIPE when the peer has gone: MSG_NOSIGNAL cannot
   reach it, and Linux has no SO_NOSIGPIPE. SIGPIPE is ignored while a TLS call runs. */
static struct sigaction tls_sigpipe;
static void tls_enter(void) {
    struct sigaction ign = {0};
    ign.sa_handler = SIG_IGN;
    sigaction(SIGPIPE, &ign, &tls_sigpipe);
    ERR_clear_error();
    errno = 0;
}
static void tls_leave(void) {
    sigaction(SIGPIPE, &tls_sigpipe, NULL);
    ERR_clear_error();
}
/* Why the TLS call that returned r failed, from OpenSSL's own strings. */
static const char *tls_why(SSL *s, int r) {
    static char why[256];
    long v = SSL_get_verify_result(s);
    unsigned long e = ERR_get_error();
    if (v != X509_V_OK)
        snprintf(
            why, sizeof why, "certificate verify failed: %s", X509_verify_cert_error_string(v));
    else if (e)
        snprintf(why, sizeof why, "%s",
            ERR_reason_error_string(e) ? ERR_reason_error_string(e) : "an unnamed OpenSSL error");
    else if (SSL_get_error(s, r) == SSL_ERROR_SYSCALL)
        snprintf(why, sizeof why, "%s",
            errno ? strerror(errno)
                  : "the peer closed the connection without close_notify, so the data may be cut");
    else if (SSL_get_error(s, r) == SSL_ERROR_ZERO_RETURN)
        snprintf(why, sizeof why, "the peer ended the TLS session");
    /* OpenSSL names a fatal error once; later calls on that session find an empty queue. */
    else if (SSL_get_error(s, r) == SSL_ERROR_SSL)
        snprintf(why, sizeof why, "the TLS session failed earlier; close the socket");
    else snprintf(why, sizeof why, "OpenSSL error %d", SSL_get_error(s, r));
    return why;
}
/* After a TLS call on a non-blocking socket returned r: wait for what OpenSSL asks, to read or to
   write, until ms after t0. 1 means call again; 0 means stop, with *why = late when the time ran
   out, or poll's reason. */
static int tls_wait(
    SSL *s, int fd, int r, struct timespec t0, long ms, const char *late, const char **why) {
    int se = SSL_get_error(s, r);
    if (se != SSL_ERROR_WANT_READ && se != SSL_ERROR_WANT_WRITE) return 0;
    int pr = wait_for(fd, se == SSL_ERROR_WANT_READ ? POLLIN : POLLOUT, t0, ms);
    if (pr == 0) *why = late;
    else if (pr < 0) *why = strerror(errno);
    return pr > 0;
}
static I tls_connect(const char *text, I hlen, I port, const char **ended) {
    /* One 10 s deadline covers the connect and the handshake. */
    static char msg[512];
    char host[256];
    struct timespec t0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    int fd = tcp_open("connect-tls", text, hlen, port, t0, host, msg, sizeof msg);
    if (fd < 0) {
        *ended = msg;
        return -1;
    }
    if (!tls_ctx) {
        tls_ctx = SSL_CTX_new(TLS_client_method());
        if (!tls_ctx || !SSL_CTX_set_min_proto_version(tls_ctx, TLS1_2_VERSION) ||
            !SSL_CTX_set_default_verify_paths(tls_ctx)) {
            const char *rs = ERR_reason_error_string(ERR_get_error());
            die("connect-tls: OpenSSL cannot set up a TLS client: %s", rs ? rs : "no reason given");
        }
        SSL_CTX_set_verify(tls_ctx, SSL_VERIFY_PEER, NULL);
        SSL_CTX_set_mode(
            tls_ctx, SSL_MODE_ENABLE_PARTIAL_WRITE | SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);
    }
    SSL *s = SSL_new(tls_ctx);
    if (!s) die("connect-tls: out of memory for a TLS session");
    /* An IP address is checked against the certificate's IP names and sends no SNI (RFC 6066). */
    unsigned char ip[16];
    int is_ip = inet_pton(AF_INET, host, ip) == 1 || inet_pton(AF_INET6, host, ip) == 1;
    const char *why = NULL;
    int r = 0;
    tls_enter();
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) < 0) why = strerror(errno);
    else if (!SSL_set_fd(s, fd)) why = "OpenSSL refused the socket";
    else if (is_ip ? !X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(s), host)
                   : !SSL_set_tlsext_host_name(s, host) ||
                         !X509_VERIFY_PARAM_set1_host(SSL_get0_param(s), host, 0))
        why = "OpenSSL cannot check a certificate against this host name: it takes ASCII labels, "
              "no trailing dot, at most 255 bytes";
    else
        while ((r = SSL_connect(s)) != 1)
            if (!tls_wait(s, fd, r, t0, 10000, "the connect and the handshake took more than 10 s",
                    &why)) {
                if (!why) why = tls_why(s, r);
                break;
            }
    if (!why && fcntl(fd, F_SETFL, fl) < 0) why = strerror(errno);
    if (why) {
        snprintf(msg, sizeof msg, "connect-tls: %s:%lld: %s", host, (long long)port, why);
        tls_leave();
        SSL_free(s);
        close(fd);
        *ended = msg;
        return -1;
    }
    tls_leave();
    if (fd >= tls_cap) {
        int nc = fd + 64;
        tls_of = realloc(tls_of, (size_t)nc * sizeof *tls_of);
        if (!tls_of) die("connect-tls: out of memory for %d socket slots", nc);
        memset(tls_of + tls_cap, 0, (size_t)(nc - tls_cap) * sizeof *tls_of);
        tls_cap = nc;
    }
    tls_of[fd] = s;
    return fd;
}
/* Ends a socket's TLS session, with close_notify when the peer still listens, then closes it. */
static int sock_close(int fd) {
    SSL *s = tls_get(fd);
    if (s) {
        tls_enter();
        SSL_shutdown(s);
        tls_leave();
        SSL_free(s);
        tls_of[fd] = NULL;
    }
    return close(fd);
}
static I tcp_listen(I port, const char **why) {
    static char msg[128];
    port_ok("listen", port);
    int fd = socket(AF_INET, SOCK_STREAM, 0), on = 1;
    if (fd < 0) {
        *why = strerror(errno);
        return -1;
    }
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons((uint16_t)port);
    if (bind(fd, (struct sockaddr *)&a, sizeof a) < 0 || listen(fd, 128) < 0) {
        snprintf(msg, sizeof msg, "listen: port %lld: %s", (long long)port, strerror(errno));
        close(fd);
        *why = msg;
        return -1;
    }
    return fd;
}
/* A client that resets before accept is done with it: accept fails with ECONNABORTED or EPROTO
   (Linux passes pending network errors through; see accept(2)) or EINVAL while the socket still
   listens, or accept succeeds and macOS then refuses socket options on it with EINVAL or
   ECONNRESET. That connection is gone, and the next accept waits for another, so accept takes the
   next one. */
static int accept_aborted(int sfd, int er, int accepted) {
    if (accepted) return er == EINVAL || er == ECONNRESET;
    if (er == ECONNABORTED || er == EPROTO) return 1;
    int on = 0;
    socklen_t l = sizeof on;
    return er == EINVAL && getsockopt(sfd, SOL_SOCKET, SO_ACCEPTCONN, &on, &l) == 0 && on;
}
/* More aborted clients in a row than a flood of hours makes: only a fault of the host reaches it.
 */
#define ACCEPT_ABORTS_MAX 1000000L
static I tcp_accept(int sfd, const char **why) {
    static char msg[160];
    for (long aborts = 0;;) {
        int cfd = accept(sfd, NULL, NULL), er = errno;
        if (cfd >= 0) {
            if (!sock_setup(cfd)) return cfd;
            er = errno;
            close(cfd);
        }
        if (!accept_aborted(sfd, er, cfd >= 0)) {
            *why = strerror(er);
            return -1;
        }
        if (++aborts == ACCEPT_ABORTS_MAX) {
            snprintf(msg, sizeof msg, "%ld clients in a row reset before accept; the last: %s",
                aborts, strerror(er));
            *why = msg;
            return -1;
        }
    }
}
/* One 30 s deadline bounds the whole call. A blocking send starts its timeout again each time the
   peer frees some room, so a peer that reads a trickle would hold it forever: the socket sends
   without blocking, and poll waits for room. */
static const char *tcp_send(int fd, const char *buf, size_t len) {
    int fl = fcntl(fd, F_GETFL, 0);
    const char *why = NULL;
    if (fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) < 0) return strerror(errno);
    struct timespec t0;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    SSL *s = tls_get(fd);
    if (s) tls_enter();
    for (size_t sent = 0; sent < len && !why;) {
        short want = POLLOUT;
        if (s) {
            int n = SSL_write(s, buf + sent, len - sent > INT_MAX ? INT_MAX : (int)(len - sent));
            if (n > 0) {
                sent += (size_t)n;
                continue;
            }
            int se = SSL_get_error(s, n);
            if (se == SSL_ERROR_WANT_READ) want = POLLIN;
            else if (se != SSL_ERROR_WANT_WRITE) {
                why = tls_why(s, n);
                break;
            }
        } else {
            ssize_t n = send(fd, buf + sent, len - sent, MSG_NOSIGNAL);
            if (n > 0) {
                sent += (size_t)n;
                continue;
            }
            if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
                why = strerror(errno);
                break;
            }
        }
        int r = wait_for(fd, want, t0, 30000);
        if (r < 0) why = strerror(errno);
        else if (r == 0) why = "timed out after 30 s";
    }
    if (s) tls_leave();
    if (fcntl(fd, F_SETFL, fl) < 0 && !why) why = strerror(errno);
    return why;
}
/* Up to most bytes, and at most 64 KiB a call. None means that the peer has closed. */
static size_t tcp_recv(int fd, I most, char *to, size_t room, const char **why) {
    if (most < 1) die("recv: expected at least 1 byte to ask for, got %lld", (long long)most);
    if (!room) die("recv: its stack has no room left");
    if (room > 65536) room = 65536;
    if ((size_t)most < room) room = (size_t)most;
    SSL *s = tls_get(fd);
    if (s) {
        /* One 30 s deadline, as in tcp_send: a blocking SSL_read starts its timeout again with each
         * byte of a record that drips in. */
        const char *late = NULL;
        int r = 0, fl = fcntl(fd, F_GETFL, 0);
        if (fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) < 0) {
            *why = strerror(errno);
            return 0;
        }
        struct timespec t0;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        tls_enter();
        while ((r = SSL_read(s, to, (int)room)) <= 0 &&
               tls_wait(s, fd, r, t0, 30000, "timed out after 30 s", &late)) {}
        *why = r > 0 || (!late && SSL_get_error(s, r) == SSL_ERROR_ZERO_RETURN) ? NULL
               : late                                                           ? late
                                                                                : tls_why(s, r);
        tls_leave();
        if (fcntl(fd, F_SETFL, fl) < 0 && !*why) *why = strerror(errno);
        return r > 0 && !*why ? (size_t)r : 0;
    }
    ssize_t n = recv(fd, to, room, 0);
    if (n < 0) {
        *why = errno == EAGAIN || errno == EWOULDBLOCK ? "timed out after 30 s" : strerror(errno);
        return 0;
    }
    return (size_t)n;
}
#endif

/* ---- the window ----
   NOTE: event gives the next event, as pop gives the next element, and 'no once the window is
   closed. Alternative: show, which runs a body for each event. It takes over the program's loop,
   and an emulator that must finish a slow step first then keeps its own copy of what came
   meanwhile. The canvas has one pixel for each point of the window and four greys, 0 black to 3
   white. With no event waiting, event shows the canvas, waits for the next frame and gives 'tick. A
   headless run gets one 'resize, then ticks. */
typedef struct {
    int k;
    I a, b;
    char text[64];
} Event; /* k: a place in event_names, -1 for the end, or WAIT until the browser has drawn */
#define WAIT -2
static uint8_t *canvas;
static int canvas_w = -1, canvas_h, closed;
static I frame_;
static void canvas_size(int w, int h) {
    free(canvas);
    canvas = NULL;
    canvas_w = w > 0 ? w : 0;
    canvas_h = h > 0 ? h : 0;
    size_t n = (size_t)canvas_w * (size_t)canvas_h;
    if (n && !(canvas = calloc(n, 1))) die("event: out of memory for a canvas of %d by %d", w, h);
}
/* v: x y w h colour. Clipped before it draws, so a far or huge rectangle costs nothing. */
static void fill_rect(const I *v) {
    if (canvas_w < 0) die("rect: there is no canvas yet. The first event makes it");
    if ((U)v[4] > 3) die("rect: colour %lld is not 0 to 3", (long long)v[4]);
    if (v[2] <= 0 || v[3] <= 0) return;
    I xe, ye;
    if (__builtin_add_overflow(v[0], v[2], &xe)) xe = INT64_MAX;
    if (__builtin_add_overflow(v[1], v[3], &ye)) ye = INT64_MAX;
    I x0 = v[0] < 0 ? 0 : v[0], x1 = xe < canvas_w ? xe : canvas_w, y0 = v[1] < 0 ? 0 : v[1],
      y1 = ye < canvas_h ? ye : canvas_h;
    if (x0 < x1)
        for (I r = y0; r < y1; r++)
            memset(canvas + r * canvas_w + x0, (int)v[4], (size_t)(x1 - x0));
}
#ifdef SLAP_SDL
static SDL_Window *window;
static SDL_Renderer *renderer;
static SDL_Texture *texture;
#define SDL(what, ok) \
    do { \
        if (!(ok)) die("event: %s: %s", what, SDL_GetError()); \
    } while (0)
static Event resized(void) {
    Event v = {.k = 7};
    int w, h;
    SDL_GetWindowSize(window, &w, &h);
    canvas_size(w, h);
    if (texture) SDL_DestroyTexture(texture);
    texture = NULL;
    if (canvas)
        SDL("SDL_CreateTexture", texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGB24,
                                     SDL_TEXTUREACCESS_STREAMING, w, h));
    v.a = canvas_w;
    v.b = canvas_h;
    return v;
}
static Event open_window(void) {
    SDL_Rect b;
    SDL("SDL_Init", SDL_Init(SDL_INIT_VIDEO) >= 0);
    SDL("SDL_GetDisplayUsableBounds", SDL_GetDisplayUsableBounds(0, &b) >= 0);
    SDL("SDL_CreateWindow", window = SDL_CreateWindow("slap", b.x, b.y, b.w, b.h,
                                SDL_WINDOW_BORDERLESS | SDL_WINDOW_RESIZABLE));
    SDL_StartTextInput(); /* sdl2-compat over SDL3 does not start it */
#ifdef __APPLE__
    SDL_SysWMinfo i;
    SDL_VERSION(&i.version);
    if (SDL_GetWindowWMInfo(window, &i))
        ((void (*)(id, SEL, BOOL))objc_msgSend)(
            (id)i.info.cocoa.window, sel_getUid("setHasShadow:"), NO);
#endif
    SDL("SDL_CreateRenderer", renderer = SDL_CreateRenderer(window, -1, 0));
    return resized();
}
static void present(void) {
    SDL_RenderClear(renderer);
    if (texture) {
        void *to;
        int pitch;
        SDL("SDL_LockTexture", !SDL_LockTexture(texture, NULL, &to, &pitch));
        for (int y = 0; y < canvas_h; y++) {
            uint8_t *d = (uint8_t *)to + y * pitch, *c = canvas + (size_t)y * (size_t)canvas_w;
            for (int x = 0; x < canvas_w; x++) {
                d[3 * x] = d[3 * x + 1] = d[3 * x + 2] = (uint8_t)(c[x] * 85);
            }
        }
        SDL_UnlockTexture(texture);
        SDL_RenderCopy(renderer, texture, NULL, NULL);
    }
    SDL_RenderPresent(renderer);
}
static Event window_event(void) {
    if (!window) return open_window();
    SDL_Event e;
    Event v = {0};
    while (SDL_PollEvent(&e)) switch (e.type) {
        case SDL_QUIT:
            closed = 1;
            SDL_DestroyWindow(window);
            SDL_Quit();
            return (Event){.k = -1};
        case SDL_WINDOWEVENT: {
            int w, h;
            if (e.window.event != SDL_WINDOWEVENT_SIZE_CHANGED) break;
            SDL_GetWindowSize(window, &w, &h);
            if (w == canvas_w && h == canvas_h) break;
            return resized();
        }
        case SDL_KEYDOWN:
        case SDL_KEYUP:
            v.k = e.type == SDL_KEYDOWN ? 1 : 2;
            v.a = e.key.keysym.sym;
            return v;
        case SDL_TEXTINPUT:
            v.k = 3;
            snprintf(v.text, sizeof v.text, "%s", e.text.text);
            return v;
        /* the event's own point: SDL_GetMouseState is already past the events still waiting */
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP:
            v.k = e.type == SDL_MOUSEBUTTONDOWN ? 4 : 5;
            v.a = e.button.x;
            v.b = e.button.y;
            return v;
        case SDL_MOUSEMOTION:
            v.k = 6;
            v.a = e.motion.x;
            v.b = e.motion.y;
            return v;
        }
#ifdef __EMSCRIPTEN__
    static int drawn;
    if (!drawn) {
        present();
        drawn = 1;
        v.k = WAIT;
        return v;
    }
    drawn = 0;
    v.a = frame_++;
    return v;
}
#else
    present();
    SDL_Delay(16);
    v.a = frame_++;
    return v;
}
#endif
#endif
/* NOTE: play puts the audio after what the speakers still have, and an empty text stops them.
   Alternative: play replaces what sounds. A player that decodes a chunk at a time would then leave
   gaps. Another rate than the last one drops what is left of it, and SDL turns any rate into the
   hardware's. Headless, nothing sounds and nothing is ever left. */
#ifdef SLAP_SDL
static SDL_AudioDeviceID speakers;
static I speakers_rate;
#endif
static void play(I rate, const char *pcm, I n) {
    if (n && (rate < 8000 || rate > 384000))
        die("play: expected a rate of 8000 to 384000 Hz, got %lld", (long long)rate);
    if (n % 4)
        die("play: expected whole frames of 4 bytes, a 16-bit left and then right sample, got %lld "
            "bytes",
            (long long)n);
#ifdef SLAP_SDL
    if (headless) return;
    if (!n) {
        if (speakers) SDL_ClearQueuedAudio(speakers);
        return;
    }
    if (speakers && speakers_rate != rate) {
        SDL_CloseAudioDevice(speakers);
        speakers = 0;
    }
    if (!speakers) {
        SDL_AudioSpec want = {
            .freq = (int)rate, .format = AUDIO_S16LSB, .channels = 2, .samples = 2048};
        if (SDL_InitSubSystem(SDL_INIT_AUDIO) < 0 ||
            !(speakers = SDL_OpenAudioDevice(NULL, 0, &want, NULL, 0)))
            die("play: no audio output at %lld Hz: %s", (long long)rate, SDL_GetError());
        speakers_rate = rate;
        SDL_PauseAudioDevice(speakers, 0);
    }
    if (SDL_QueueAudio(speakers, pcm, (Uint32)n) < 0)
        die("play: %lld bytes: %s", (long long)n, SDL_GetError());
#else
    (void)pcm;
#endif
}
/* The bytes that the device has not taken yet. Its own buffer of 2048 frames counts as played */
static I queued(void) {
#ifdef SLAP_SDL
    if (speakers) return SDL_GetQueuedAudioSize(speakers);
#endif
    return 0;
}
static Event next_event(void) {
    if (closed) return (Event){.k = -1};
#ifdef SLAP_SDL
    if (!headless) return window_event();
#endif
    if (canvas_w < 0) {
        canvas_size(640, 480);
        return (Event){.k = 7, .a = 640, .b = 480};
    }
    return (Event){.a = frame_++};
}

/* The POISON build tests the checker: it overwrites what is given back, and stops when a program
   breaks a rule of memory that the checker should have proved, whether or not the output shows it.
 */
#ifdef POISON
#define TEST(x) x
static char open_[LANES],
    *ends[LANES]; /* whether a pile is open there, and where its finished lists end */
static int lane_of(I p) {
    char *a = (char *)p;
    return a < lanes || a >= lanes + LANES * (LANE_BYTES + GUARD)
               ? -1
               : (int)((size_t)(a - lanes) / (LANE_BYTES + GUARD));
}
static void reads(I p, I bytes) {
    int l = lane_of(p);
    if (l >= 0 && bytes && !open_[l] && (char *)p + bytes > top_[l])
        die("this reads memory that was given back: a bug in slap");
}
static void writes(I p) {
    int l = lane_of(p);
    if (l >= 0 && (char *)p < ends[l]) die("this changes a finished list: a bug in slap");
}
/* A test sets SHOTS to a number of ticks and EVENTS to places like "3 text abc": the events that
   come before a tick. After each tick comes a hash of the canvas, and after the last one the window
   closes. Gives 0 when it is the next tick's turn */
static void shot(void) {
    U h = 14695981039346656037u, x = 0;
    for (size_t i = 0, n = (size_t)canvas_w * (size_t)canvas_h; i < n; i += 8) {
        memcpy(&x, canvas + i, n - i < 8 ? n - i : 8);
        h = (h ^ x) * 1099511628211u;
        h ^= h >> 32;
    }
    printf("shot %016llx\n", (unsigned long long)h);
}
static int scripted(Event *v) {
    static const char *s;
    static int ticked;
    if (!getenv("SHOTS") || canvas_w < 0) return 0;
    if (!s) s = getenv("EVENTS") ? getenv("EVENTS") : "";
    if (ticked) shot();
    ticked = 0;
    int at, used;
    char name[16];
    if (sscanf(s, "%d %15s%n", &at, name, &used) != 2 || at != frame_) {
        ticked = frame_ < atoi(getenv("SHOTS"));
        *v = (Event){.k = -1};
        closed = !ticked;
        return closed;
    }
    *v = (Event){0};
    while (strcmp(event_names[v->k], name)) v->k++;
    s += used + 1;
    int n = (int)strcspn(s, "\n");
    if (v->k == 3) snprintf(v->text, sizeof v->text, "%.*s", n, s);
    else sscanf(s, "%lld %lld", (long long *)&v->a, (long long *)&v->b);
    if (v->k == 7) canvas_size((int)v->a, (int)v->b);
    s += n + 1;
    return 1;
}
static void played(I rate, const char *pcm, I n) {
    U h = 14695981039346656037u;
    for (I i = 0; i < n; i++) h = (h ^ (unsigned char)pcm[i]) * 1099511628211u;
    if (getenv("SHOTS"))
        printf("play %lld %lld %016llx\n", (long long)rate, (long long)n, (unsigned long long)h);
}
#else
#define TEST(x)
#endif
/* NOTE: print shows a text as text when each byte is printable ASCII, and as its numbers otherwise.
   Alternative: write the bytes as they are, as out and say do. A stranger's text could then forge a
   line of a log, or steer the terminal. */
static int plain(const char *p, I n) {
    for (I i = 0; i < n; i++)
        if (p[i] < 32 || p[i] > 126) return 0;
    return 1;
}
/* a text that reads back as d in the fewest digits that %g finds, with a point, so it never reads
   as an int. A float holds 15 digits, and fewer below 2^-1022. A nan prints as nan on every system:
   glibc puts a minus before a negative one */
static const char *float_text(double d) {
    static char b[40];
    if (d != d) return "nan";
    for (int p = fabs(d) < 0x1p-1022 ? 1 : 15; p <= 17; p++) {
        snprintf(b, 40, "%.*g", p, d);
        if (strtod(b, NULL) == d) break;
    }
    if (!strpbrk(b, ".eni")) strcat(b, ".0");
    return b;
}
/* The syntax is checked here, since strtod also takes blanks, hex, inf and nan. A number past the
   largest float, or closer to 0 than the smallest, is refused. to is room for the text and the 0
   that strtod needs after it */
static int text_float(const char *s, I n, char *to, double *d) {
    const char *p = s, *end = s + n, *from;
    int some = 0;
#define DIGITS \
    from = p; \
    while (p < end && *p >= '0' && *p <= '9') p++; \
    if (p == from) return 0;
    p += p < end && *p == '-';
    DIGITS if (p < end && *p == '.') {
        p++;
        DIGITS
    }
    for (from = s; from < p; from++) some |= *from >= '1' && *from <= '9';
    if (p < end && (*p == 'e' || *p == 'E')) {
        p++;
        p += p < end && (*p == '-' || *p == '+');
        DIGITS
    }
    if (p != end) return 0;
    memcpy(to, s, (size_t)n);
    to[n] = 0;
    *d = strtod(to, NULL);
    return !isinf(*d) && (*d != 0 || !some);
}
/* The C library decodes, so this file holds no UTF-8 decoder. macOS's mbrtowc takes surrogates and
   code points past U+10FFFF, which are no UTF-8, so the decoded value is checked. Gives the index
   of the first bad byte, or -1 */
static I utf8_bad(const char *s, I n) {
    static locale_t loc;
    const char *names[] = {"en_US.UTF-8", "C.UTF-8", "UTF-8"};
    for (int i = 0; i < 3 && !loc; i++) loc = newlocale(LC_CTYPE_MASK, names[i], (locale_t)0);
    if (!loc)
        die("str-utf8: expected one of the locales en_US.UTF-8, C.UTF-8 or UTF-8 on this system, "
            "got none. Run `locale -a` and install one");
    locale_t old = uselocale(loc);
    mbstate_t st;
    memset(&st, 0, sizeof st);
    I at = 0;
    while (at < n) {
        wchar_t c;
        size_t r = mbrtowc(&c, s + at, (size_t)(n - at), &st);
        if (r == (size_t)-1 || r == (size_t)-2 || (c >= 0xD800 && c <= 0xDFFF) ||
            (unsigned long)c > 0x10FFFF)
            break;
        at += r ? (I)r : 1;
    }
    uselocale(old);
    return at < n ? at : -1;
}
/* The text of a value goes to to_, on a stack, and to stdout for the shell, which shows what lies
 * there */
static char *to_;
static void emit_n(const char *s, size_t n) {
    if (!to_) {
        fwrite(s, 1, n, stdout);
        return;
    }
    if (n + 8 > room_at(to_)) full();
    memcpy(to_, s, n);
    to_ += n;
}
static void emits(const char *s) { emit_n(s, strlen(s)); }
static void prt(int t, const I *v, int in) {
    t = find(t);
    Ty x = ty[t];
    char b[32];
    switch (x.k) {
    case T_INT:
    case T_BYTE: emit_n(b, (size_t)snprintf(b, sizeof b, "%lld", (long long)*v)); break;
    case T_BOOL: emits(*v ? "true" : "false"); break;
    case T_FLT: {
        double d;
        memcpy(&d, v, 8);
        emits(float_text(d));
        break;
    }
    case T_SYM:
        emits("'");
        emits(syms[*v]);
        break;
    case T_SEQ: {
        const I *p = (const I *)v[0];
        if (ty[find(x.b)].k == ID_FIX) {
            int z = size(x.a);
            emits("[");
            for (I i = 0; i < v[0]; i++) {
                if (i) emits(" ");
                prt(x.a, v + 1 + i * z, 1);
            }
            emits("]");
            break;
        }
        if (elems(x.a) < 0 && plain((const char *)p, v[1])) {
            TEST(reads(v[0], v[1]);) if (in) emits("\"");
            emit_n((const char *)p, (size_t)v[1]);
            if (in) emits("\"");
            break;
        }
        int z = size(x.a);
        TEST(reads(v[0], elems(x.a) < 0 ? v[1] : 8 * z * v[1]);) emits("[");
        for (I i = 0; i < v[1]; i++) {
            if (i) emits(" ");
            I c;
            if (elems(x.a) < 0) c = ((const unsigned char *)p)[i];
            prt(x.a, elems(x.a) < 0 ? &c : p + i * z, 1);
        }
        emits("]");
        break;
    }
    case T_REF: emits("ref"); break;
    case T_REC: {
        Field f[256];
        int n = fields(x.a, f);
        emits("{");
        for (int i = 0; i < n; i++) {
            emits(i ? " '" : "'");
            emits(syms[f[i].s]);
            emits(" ");
            prt(f[i].t, v + f[i].o, 1);
        }
        emits("}");
        break;
    }
    case T_TAG: {
        Field f[256];
        int n = fields(x.a, f), l = lone(t);
        for (int i = 0; i < n; i++)
            if (l || f[i].s == *v) {
                prt(f[i].t, v + !l, 1);
                emits(" '");
                emits(syms[f[i].s]);
                break;
            }
        break;
    }
    default: emits("{}");
    }
}
static int eqv(int t, const I *a, const I *b) {
    t = find(t);
    Ty x = ty[t];
    switch (x.k) {
    case T_INT:
    case T_BOOL:
    case T_SYM:
    case T_BYTE:
    case T_REF: return *a == *b;
    case T_FLT: {
        double p, q;
        memcpy(&p, a, 8);
        memcpy(&q, b, 8);
        return p == q;
    }
    case T_SEQ: {
        if (ty[find(x.b)].k == ID_FIX) {
            int z = size(x.a);
            if (a[0] != b[0]) return 0;
            for (I i = 0; i < a[0]; i++)
                if (!eqv(x.a, a + 1 + i * z, b + 1 + i * z)) return 0;
            return 1;
        }
        if (a[1] != b[1]) return 0;
        if (elems(x.a) < 0) return !memcmp((void *)a[0], (void *)b[0], (size_t)a[1]);
        int z = size(x.a);
        for (I i = 0; i < a[1]; i++)
            if (!eqv(x.a, (I *)a[0] + i * z, (I *)b[0] + i * z)) return 0;
        return 1;
    }
    case T_REC: {
        Field f[256];
        int n = fields(x.a, f);
        for (int i = 0; i < n; i++)
            if (!eqv(f[i].t, a + f[i].o, b + f[i].o)) return 0;
        return 1;
    }
    case T_TAG: {
        Field f[256];
        int n = fields(x.a, f);
        if (lone(t)) return eqv(f[0].t, a, b);
        if (*a != *b) return 0;
        for (int i = 0; i < n; i++)
            if (f[i].s == *a) return eqv(f[i].t, a + 1, b + 1);
        return 1;
    }
    default: return 1;
    }
}
static char *bytes_to(int l, char **L, const char *s, size_t n) {
    char *p = L[l];
    if (n + 8 > room_at(p)) full();
    memcpy(p, s, n);
    L[l] = p + n;
    return p;
}
static I *words_at(int l, char **L) { return (I *)(L[l] = (char *)(((U)L[l] + 7) & ~(U)7)); }
static inline double D(I v) {
    double d;
    memcpy(&d, &v, 8);
    return d;
}
static inline I B(double d) {
    I v;
    memcpy(&v, &d, 8);
    return v;
}
typedef struct {
    int *pc;
    I *fp;
    char **L;
    Fn *f;
    I *to;
} Call;
/* ---- the profile ----
   NOTE: A thread sets ticked once in each millisecond, and the next op charges the time to the op
   before it. Alternative: a timer's signal. macOS holds it back until the program enters the
   kernel, so an op that touches new memory gets the time of the ones before it. Second alternative:
   read the clock at each op. That takes longer than most ops do. A plain run never comes here. */
typedef struct {
    int up, sym, kid, next;
    U ns;
} Spot;
static Spot *spots;
static int nspots = 1, cspots; /* a tree of call paths, from 0, the program */
static volatile sig_atomic_t ticked;
static U charged;
static struct {
    int *pc, nc;
    Call *cs;
} was; /* the op that runs now, and the calls around it */
/* recursion folds: a word that is on the path already is that place on it. So does if right inside
 * if, which a later clause of a chain is */
static int spot(int n, int s) {
    if (spots[n].sym == s && is_prim(s) == P_IF) return n;
    if (!is_prim(s))
        for (int a = n; a; a = spots[a].up)
            if (spots[a].sym == s) return a;
    for (int k = spots[n].kid; k; k = spots[k].next)
        if (spots[k].sym == s) return k;
    if (nspots == cspots) spots = realloc(spots, sizeof *spots * (size_t)(cspots *= 2));
    spots[nspots] = (Spot){n, s, 0, spots[n].kid, 0};
    return spots[n].kid = nspots++;
}
static int spot_in(int n, int w) { return w ? spot(spot_in(n, within[w].up), within[w].sym) : n; }
static void charge(void) {
    struct timespec t;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &t);
    U now = (U)t.tv_sec * 1000000000u + (U)t.tv_nsec;
    ticked = 0;
    int n = 0;
    if (was.pc) {
        for (int i = 0; i < was.nc; i++) n = spot_in(n, insides[was.cs[i].pc - 5 - code]);
        n = spot_in(n, insides[was.pc - code]);
        spots[n].ns += now - charged;
    }
    charged = now;
}
static void path_text(int n) {
    if (spots[n].up) {
        path_text(spots[n].up);
        fputc(';', stderr);
    }
    fputs(n ? syms[spots[n].sym] : "(program)", stderr);
}
static void report(void) {
    charge();
    fflush(stdout);
    for (int n = 0; n < nspots; n++)
        if (spots[n].ns) {
            path_text(n);
            fprintf(stderr, " %llu\n", (unsigned long long)spots[n].ns);
        }
}
static void *ticks(void *none) {
    for (struct timespec ms = {0, 1000000};;) {
        nanosleep(&ms, NULL);
        ticked = 1;
    }
    return none;
}
static void start_profile(void) {
    spots = calloc((size_t)(cspots = 1024), sizeof *spots);
    pthread_t t;
    int er = pthread_create(&t, NULL, ticks, NULL);
    if (er) err("--profile can't start its clock: %s", strerror(er));
    charge();
    atexit(report);
}
/* where the program goes on. In a browser, event leaves vm with 1 to let the page draw, and the
 * next frame calls it again */
typedef struct {
    int *pc;
    I *fp;
    char **L;
    Call *cs;
    int nc;
} Vm;
static Vm held;
static int vm(void) {
#define X(n) &&Z_##n,
    static void *const real[] = {OPS(X)};
    static void *lab[] = {OPS(X)}; /* for a profile, each op goes through Z_STEP */
#undef X
    if (profile)
        for (size_t i = 0; i < sizeof lab / sizeof *lab; i++) lab[i] = &&Z_STEP;
    int nc = held.nc, *pc = held.pc;
    I *fp = held.fp, *G = stack + mx;
    char **L = held.L;
    Call *cs = held.cs;
    int oks = sym("ok"), nos = sym("no");
    if (fns[0]->frame > (int)STACK_WORDS / 2)
        err("the program's values and names need %d words, and the most is %d", fns[0]->frame,
            (int)STACK_WORDS / 2);
#define NEXT goto *lab[*pc]
#define F(i) fp[pc[i]]
#define BINOP(n, x) \
    Z_##n : { \
        I a = F(2), b = F(3); \
        F(1) = (I)(x); \
        pc += 4; \
        NEXT; \
    } \
    Z_##n##K : { \
        I a = F(2), b = pc[3]; \
        F(1) = (I)(x); \
        pc += 4; \
        NEXT; \
    }
#define FBIN(n, x) \
    Z_##n : { \
        double a = D(F(2)), b = D(F(3)); \
        F(1) = x; \
        pc += 4; \
        NEXT; \
    }
    NEXT;
Z_MOVI:
    F(1) = imm(pc + 2);
    pc += 4;
    NEXT;
Z_MOV1:
    F(1) = F(2);
    pc += 3;
    NEXT;
Z_MOV2: {
    I a = F(2), b = fp[pc[2] + 1];
    F(1) = a;
    fp[pc[1] + 1] = b;
    pc += 3;
    NEXT;
}
Z_MOVN:
    memmove(&F(1), &F(2), sizeof(I) * (size_t)pc[3]);
    pc += 4;
    NEXT;
Z_MOVG: {
    I *d = &F(1), *s = G + pc[2];
    for (int i = 0; i < pc[3]; i++) d[i] = s[i];
    pc += 4;
    NEXT;
}
Z_SWAP1: {
    I t = F(1);
    F(1) = F(2);
    F(2) = t;
    pc += 3;
    NEXT;
}
Z_SWAPN: {
    I *p = &F(1), t[600];
    int a = pc[2], b = pc[3], n = a + b;
    if (a <= 600) {
        memcpy(t, p, sizeof(I) * (size_t)a);
        memmove(p, p + a, sizeof(I) * (size_t)b);
        memcpy(p + b, t, sizeof(I) * (size_t)a);
    } else
        for (int k = 0; k < 3; k++) /* turn round the whole, then each part */
            for (int i = k == 2 ? b : 0, j = (k == 1 ? b : n) - 1; i < j; i++, j--) {
                I x = p[i];
                p[i] = p[j];
                p[j] = x;
            }
    pc += 4;
    NEXT;
}
Z_STR:
    F(1) = (I)strs[pc[2]].w;
    fp[pc[1] + 1] = strs[pc[2]].n;
    pc += 3;
    NEXT;
    BINOP(ADD, (U)a + (U)b)
    BINOP(SUB, (U)a - (U)b)
    BINOP(MUL, (U)a * (U)b)
    BINOP(BAND, a & b) BINOP(BOR, a | b) BINOP(BXOR, a ^ b) BINOP(SHL,
        b < 0 || b > 63 ? (at_pc = pc, die("shl: a shift by %lld", (long long)b), 0) : (U)a << b)
        BINOP(SHR, b < 0 || b > 63 ? (at_pc = pc, die("shr: a shift by %lld", (long long)b), 0)
                                   : (U)a >> b) BINOP(LT, a < b) BINOP(EQ, a == b)
            BINOP(DIV, !b || (b == -1 && a == INT64_MIN)
                           ? (at_pc = pc, die("div: %lld by %lld", (long long)a, (long long)b), 0)
                           : a / b - (a % b < 0 ? b > 0 ? 1 : -1 : 0)) BINOP(MOD,
                !b || (b == -1 && a == INT64_MIN)
                    ? (at_pc = pc, die("mod: %lld by %lld", (long long)a, (long long)b), 0)
                    : (U)(a % b) + (a % b < 0 ? b > 0 ? (U)b : -(U)b : 0)) FBIN(FADD, B(a + b))
                FBIN(FSUB, B(a - b)) FBIN(FMUL, B(a * b)) FBIN(FDIV, B(a / b))
                    FBIN(ATAN2, B(atan2(a, b))) FBIN(FLT, a < b) FBIN(FGE, a >= b) Z_ITOF
        : F(1) = B((double)F(2));
    pc += 3;
    NEXT;
Z_FTOI: {
    double d = D(F(2));
    if (!(d >= -9223372036854775808.0 && d < 9223372036854775808.0))
        at_pc = pc, die("ftoi: %g does not fit an int", d);
    F(1) = (I)d;
    pc += 3;
    NEXT;
}
Z_SQRT:
    F(1) = B(__builtin_sqrt(D(F(2))));
    pc += 3;
    NEXT;
Z_EXP:
    F(1) = B(exp(D(F(2))));
    pc += 3;
    NEXT;
Z_LOG:
    F(1) = B(log(D(F(2))));
    pc += 3;
    NEXT;
Z_ITOB: {
    I v = F(2);
    if ((U)v > 255) at_pc = pc, die("itob: %lld is not a byte: 0 to 255", (long long)v);
    F(1) = v;
    pc += 3;
    NEXT;
}
Z_EQB: {
    I *a = &F(2), *b = &F(3);
    F(1) = a[1] == b[1] && !memcmp((void *)a[0], (void *)b[0], (size_t)a[1]);
    pc += 5;
    NEXT;
}
Z_EQS: {
    I *a = &F(2), *b = &F(3);
    F(1) = a[1] == b[1] && !memcmp((void *)a[0], (void *)b[0], sizeof(I) * (size_t)a[1]);
    pc += 5;
    NEXT;
}
Z_EQT:
    at_pc = pc;
    F(1) = eqv(pc[4], &F(2), &F(3));
    pc += 5;
    NEXT;
Z_JMP:
    pc = code + pc[1];
    NEXT;
Z_JZ:
    pc = F(1) ? pc + 3 : code + pc[2];
    NEXT;
Z_JNZ:
    pc = F(1) ? code + pc[2] : pc + 3;
    NEXT;
Z_JNLT:
    pc = F(1) < F(2) ? pc + 4 : code + pc[3];
    NEXT;
Z_JNLTK:
    pc = F(1) < pc[2] ? pc + 4 : code + pc[3];
    NEXT;
Z_JNEQ:
    pc = F(1) == F(2) ? pc + 4 : code + pc[3];
    NEXT;
Z_JNEQK:
    pc = F(1) == pc[2] ? pc + 4 : code + pc[3];
    NEXT;
Z_JNTAG:
    pc = F(1) == pc[2] ? pc + 4 : code + pc[3];
    NEXT;
Z_SWITCH: {
    U k = (U)F(1) - (U)pc[2];
    if (k > (U)pc[3]) k = (U)pc[3];
    pc = code + pc[4 + k];
    NEXT;
}
Z_EACHI: {
    I a = F(2), b = fp[pc[2] + 1];
    F(1) = a;
    fp[pc[1] + 1] = b;
    pc += 3;
    NEXT;
}
Z_EACHN: {
    I *s = &F(1);
    if (!s[1]) {
        pc = code + pc[4];
        NEXT;
    }
    TEST(at_pc = pc; reads(s[0], 8 * pc[3]);) s[1]--;
    I *q = (I *)s[0], *d = &F(2);
    int n = pc[3];
    for (int i = 0; i < n; i++) d[i] = q[i];
    s[0] = (I)(q + n);
    pc += 5;
    NEXT;
}
Z_EACHB: {
    I *s = &F(1);
    if (!s[1]) {
        pc = code + pc[4];
        NEXT;
    }
    TEST(at_pc = pc; reads(s[0], 1);) s[1]--;
    F(2) = *(unsigned char *)s[0]++;
    pc += 5;
    NEXT;
}
Z_PILE:
    TEST(at_pc = pc;
        if (open_[&L[pc[1]] - top_]++) die("two piles are open on one stack: a bug in slap");)
    F(2) = (I)words_at(pc[1], L);
    fp[pc[2] + 1] = 0;
    pc += 3;
    NEXT;
Z_TOP: {
    char *t = (char *)F(2) + fp[pc[2] + 1] * (pc[3] < 0 ? 1 : 8 * pc[3]);
    L[pc[1]] = t;
    TEST(int l = (int)(&L[pc[1]] - top_); open_[l] = 0; ends[l] = t;)
    if (t > high_[&L[pc[1]] - top_]) high_[&L[pc[1]] - top_] = t;
    pc += 4;
    NEXT;
}
Z_FPUSH: {
    I *h = &F(1), *v = &F(2);
    int n = pc[3];
    if (h[0] == pc[4]) at_pc = pc, die("push: all %d slots are full", pc[4]);
    I *d = h + 1 + h[0]++ * n;
    for (int k = 0; k < n; k++) d[k] = v[k];
    pc += 5;
    NEXT;
}
Z_FPOP: {
    I *h = &F(1), *d = &F(2);
    int n = pc[3];
    if (!h[0]) d[0] = nos;
    else {
        I *q = h + 1 + --h[0] * n;
        d[0] = oks;
        for (int k = 0; k < n; k++) d[1 + k] = q[k];
    }
    pc += 4;
    NEXT;
}
Z_FGET: {
    I *h = &F(1), *d = &F(2), i = *d;
    int n = pc[3];
    if ((U)i >= (U)h[0]) {
        d[0] = nos;
        d[1] = h[0];
        d[2] = i;
    } else {
        d[0] = oks;
        for (int k = 0; k < n; k++) d[1 + k] = h[1 + i * n + k];
    }
    pc += 4;
    NEXT;
}
Z_FSET: {
    I *h = &F(1), *v = &F(2);
    int n = pc[3];
    I i = v[n];
    if ((U)i >= (U)h[0]) {
        v[0] = nos;
        v[1] = h[0];
        v[2] = i;
    } else {
        for (int k = 0; k < n; k++) h[1 + i * n + k] = v[k];
        v[0] = oks;
    }
    pc += 4;
    NEXT;
}
Z_FEACH: {
    I *s = &F(1);
    int n = pc[3];
    if (s[0] == s[1]) {
        pc = code + pc[4];
        NEXT;
    }
    I *d = &F(2), *q = s + 2 + s[0]++ * n;
    for (int i = 0; i < n; i++) d[i] = q[i];
    pc += 5;
    NEXT;
}
Z_PUSH1: {
    I *h = &F(1), v = F(2);
    ROOM((I *)h[0] + h[1], 8);
    ((I *)h[0])[h[1]] = v;
    h[1]++;
    pc += 3;
    NEXT;
}
Z_PUSHN: {
    I *h = &F(1), *v = &F(2);
    int n = pc[3];
    I *d = (I *)h[0] + h[1]++ * n;
    ROOM(d, 8 * n);
    for (int i = n; i--;) d[i] = v[i];
    pc += 4;
    NEXT;
}
Z_PUSHB: {
    I *h = &F(1), v = F(2);
    ROOM((char *)h[0] + h[1], 1);
    ((unsigned char *)h[0])[h[1]] = (unsigned char)v;
    h[1]++;
    pc += 3;
    NEXT;
}
Z_PUSHALL: {
    I *h = &F(1), *l = &F(2), z = pc[3] < 0 ? 1 : 8 * pc[3];
    TEST(at_pc = pc; reads(l[0], l[1] * z);) char *to = (char *)h[0] + h[1] * z;
    size_t n = (size_t)(l[1] * z);
    if (n + 8 > room_at(to)) at_pc = pc, full();
    if (n) memcpy(to, (char *)l[0], n);
    h[1] += l[1];
    pc += 4;
    NEXT;
}
Z_POUR: {
    I *q = &F(1), *h = q + 2, a = q[4], b = q[5], z = pc[2] < 0 ? 1 : 8 * pc[2];
    if (a < 0 || b < a || b > q[1])
        at_pc = pc,
        die("pour: %lld to %lld of a pile of %lld", (long long)a, (long long)b, (long long)q[1]);
    char *to = (char *)h[0] + h[1] * z;
    size_t n = (size_t)((b - a) * z);
    TEST(at_pc = pc; reads(q[0] + a * z, (I)n);) if (n + 8 > room_at(to)) at_pc = pc, full();
    if (n) memcpy(to, (char *)q[0] + a * z, n);
    h[1] += b - a;
    pc += 3;
    NEXT;
}
Z_POP: {
    I *h = &F(1);
    int n = pc[2];
    if (!h[1]) h[2] = nos;
    else if (n < 0) {
        h[2] = oks;
        h[3] = ((unsigned char *)h[0])[--h[1]];
    } else {
        I *q = (I *)h[0] + --h[1] * n;
        h[2] = oks;
        for (int i = 0; i < n; i++) h[3 + i] = q[i];
    }
    pc += 3;
    NEXT;
}
Z_GET: {
    I *h = &F(1), i = F(2);
    int n = pc[3];
    if ((U)i >= (U)h[1]) {
        h[2] = nos;
        h[3] = h[1];
        h[4] = i;
    } else {
        I *q = (I *)h[0] + i * n;
        TEST(at_pc = pc; reads((I)q, 8 * n);) h[2] = oks;
        for (int k = 0; k < n; k++) h[3 + k] = q[k];
    }
    pc += 4;
    NEXT;
}
Z_GETB: {
    I *h = &F(1), i = F(2);
    if ((U)i >= (U)h[1]) {
        h[2] = nos;
        h[3] = h[1];
        h[4] = i;
    } else {
        TEST(at_pc = pc; reads(h[0] + i, 1);) h[2] = oks;
        h[3] = ((unsigned char *)h[0])[i];
    }
    pc += 4;
    NEXT;
}
Z_SET: {
    I *h = &F(1);
    int n = pc[2];
    I i = h[2 + (n < 0 ? 1 : n)];
    TEST(at_pc = pc; writes(h[0]);) if ((U)i >= (U)h[1]) {
        h[2] = nos;
        h[3] = h[1];
        h[4] = i;
    }
    else if (n < 0) {
        ((unsigned char *)h[0])[i] = (unsigned char)h[2];
        h[2] = oks;
    }
    else {
        I *q = (I *)h[0] + i * n;
        for (int k = 0; k < n; k++) q[k] = h[2 + k];
        h[2] = oks;
    }
    pc += 3;
    NEXT;
}
Z_SLICE: {
    I *h = &F(1), a = h[2], b = h[3];
    if (a < 0 || b < a || b > h[1])
        at_pc = pc,
        die("slice: %lld to %lld of a list of %lld", (long long)a, (long long)b, (long long)h[1]);
    h[0] += a * (pc[2] < 0 ? 1 : pc[2] * 8);
    h[1] = b - a;
    pc += 3;
    NEXT;
}
Z_REF: {
    I *h = &F(1), i = h[2];
    if ((U)i >= (U)h[1]) {
        h[2] = nos;
        h[3] = h[1];
        h[4] = i;
    } else {
        h[2] = oks;
        h[3] = h[0] + i * (pc[2] < 0 ? 1 : 8 * pc[2]);
    }
    pc += 3;
    NEXT;
}
Z_LOAD: {
    I *d = &F(1), *q = (I *)*d + pc[2];
    TEST(at_pc = pc; reads((I)q, 8 * pc[3]);) for (int i = 0, n = pc[3]; i < n; i++) d[i] = q[i];
    pc += 4;
    NEXT;
}
Z_LOADB:
    TEST(at_pc = pc; reads(F(1), 1);) F(1) = *(unsigned char *)F(1);
    pc += 4;
    NEXT;
Z_STORE: {
    I *h = &F(1);
    int n = pc[2];
    TEST(at_pc = pc; writes(h[n < 0 ? 1 : n]); reads(h[n < 0 ? 1 : n], n < 0 ? 1 : 8 * n);)
    if (n < 0) *(unsigned char *)h[1] = (unsigned char)h[0];
    else
        for (int i = 0; i < n; i++) ((I *)h[n])[i] = h[i];
    pc += 3;
    NEXT;
}
Z_WRITE: {
    I *s = &F(2);
    at_pc = pc;
    const char *why = write_file((char *)s[0], s[1], (unsigned char *)s[2], (size_t)s[3]);
    if (!why) s[0] = oks;
    else {
        size_t n = strlen(why);
        s[1] = (I)bytes_to(pc[1], L, why, n);
        s[0] = nos;
        s[2] = (I)n;
    }
    pc += 3;
    NEXT;
}
Z_READ: {
    I *d = &F(2);
    at_pc = pc;
    char *to = L[pc[1]];
    size_t n;
    const char *why = read_file((char *)d[0], d[1], 1, 0, 0, to, room_at(to), &n);
    if (0) {
    Z_READAT:
        d = &F(2);
        at_pc = pc;
        to = L[pc[1]];
        why = read_file((char *)d[0], d[1], 0, d[2], d[3], to, room_at(to), &n);
    }
    if (why) bytes_to(pc[1], L, why, n = strlen(why));
    L[pc[1]] = to + n;
    d[0] = why ? nos : oks;
    d[1] = (I)to;
    d[2] = (I)n;
    pc += 3;
    NEXT;
}
Z_LS: {
    I *d = &F(2), n;
    at_pc = pc;
    char *to = L[pc[1]];
    const char *why = list_dir((char *)d[0], d[1], &to, &n);
    if (why) bytes_to(pc[1], L, why, (size_t)(n = (I)strlen(why)));
    L[pc[1]] = to + (why ? n : 16 * n);
    d[0] = why ? nos : oks;
    d[1] = (I)to;
    d[2] = n;
    pc += 3;
    NEXT;
}
Z_TEXT: {
    I *d = &F(2);
    at_pc = pc;
    char *from = to_ = L[pc[1]];
    prt(pc[3], d, 0);
    d[0] = (I)from;
    d[1] = to_ - from;
    L[pc[1]] = to_;
    to_ = NULL;
    pc += 4;
    NEXT;
}
Z_STRFLT: {
    I *d = &F(2);
    at_pc = pc;
    double v;
    TEST(reads(d[0], d[1]);) if (text_float((char *)d[0], d[1], L[pc[1]], &v)) {
        d[0] = oks;
        d[1] = B(v);
    }
    else d[0] = nos; pc += 3;
    NEXT;
}
Z_UTF8: {
    I *d = &F(2);
    at_pc = pc;
    TEST(reads(d[0], d[1]);) I at = utf8_bad((char *)d[0], d[1]);
    if (at < 0) {
        d[2] = d[1];
        d[1] = d[0];
        d[0] = oks;
    } else {
        d[0] = nos;
        d[1] = at;
    }
    pc += 3;
    NEXT;
}
Z_ARGS: {
    I h[512];
    int n = gargc;
    at_pc = pc;
    if (n > 256) die("args: %d arguments; the limit is 256", n);
    for (int i = 0; i < n; i++) {
        h[2 * i + 1] = (I)strlen(gargv[i]);
        h[2 * i] = (I)bytes_to(pc[1], L, gargv[i], strlen(gargv[i]));
    }
    I *p = words_at(pc[1], L);
    memcpy(p, h, sizeof(I) * 2 * (size_t)n);
    L[pc[1]] = (char *)(p + 2 * n);
    F(2) = (I)p;
    fp[pc[2] + 1] = n;
    pc += 3;
    NEXT;
}
Z_MILLIS: {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    F(1) = (I)t.tv_sec * 1000 + t.tv_nsec / 1000000;
    pc += 2;
    NEXT;
}
Z_DATETIME: {
    at_pc = pc;
    struct tm d;
    I *v = &F(1);
    if (!pc[3]) {
        time_t t = time(NULL);
        if (t == (time_t)-1 || !localtime_r(&t, &d))
            die("datetime: the system clock cannot be read");
    } else {
        /* a day at midnight UTC. timegm carries a month or a day past its end over into the next,
           so a calendar needs no arithmetic of its own. macOS counts no year before 1900, so no
           platform does */
        I y = v[0], m = v[1], day = v[2], most = 10000000;
        struct tm in = {0};
        time_t t = -1;
        if (y >= -most && y <= most && m >= -most && m <= most && day >= -most && day <= most) {
            in.tm_year = (int)(y - 1900);
            in.tm_mon = (int)m;
            in.tm_mday = (int)day;
            t = timegm(&in);
        }
        if (t == (time_t)-1 || !gmtime_r(&t, &d) || d.tm_year < 0 || d.tm_year > 8099)
            die("calendar: expected a day in the years 1900 to 9999, got year %lld, month %lld (0 "
                "is January), day %lld",
                (long long)y, (long long)m, (long long)day);
    }
    I w[9] = {(I)d.tm_year + 1900, d.tm_mon, d.tm_mday, d.tm_hour, d.tm_min, d.tm_sec, d.tm_wday,
        d.tm_yday, d.tm_isdst > 0};
    Field f[256];
    int n = fields(pc[2], f);
    for (int i = 0; i < n; i++)
        for (int k = 0; k < 9; k++)
            if (!strcmp(syms[f[i].s], date_names[k])) v[f[i].o] = w[k];
    pc += 4;
    NEXT;
}
Z_EVENT: {
    at_pc = pc;
    I *d = &F(2);
    Event v;
    TEST(if (!scripted(&v))) v = next_event();
    if (v.k == WAIT) {
        held = (Vm){pc, fp, L, cs, nc};
        return 1;
    }
    if (v.k < 0) d[0] = nos;
    else {
        d[0] = oks;
        d[1] = sym(event_names[v.k]);
        if (v.k == 3) {
            d[2] = (I)bytes_to(pc[1], L, v.text, strlen(v.text));
            d[3] = (I)strlen(v.text);
        } else if (v.k < 3) d[2] = v.a;
        else {
            d[2] = v.k == 7 ? v.b : v.a;
            d[3] = v.k == 7 ? v.a : v.b;
        }
    } /* {'h 'w} and {'x 'y} */
    pc += 3;
    NEXT;
}
#ifdef __EMSCRIPTEN__
Z_TCP:
    NEXT;
#else
/* a word that takes a socket leaves it there, and its answer above it */
Z_TCP: {
    at_pc = pc;
    I *d = &F(2);
    int p = pc[3];
    const char *why = NULL;
    char *to = L[pc[1]];
    size_t n = 0;
    if (p == P_CLOSE) {
        if (sock_close((int)*d)) die("close: socket %lld: %s", (long long)*d, strerror(errno));
        pc += 4;
        NEXT;
    }
    I v = p == P_CONNECT  ? tcp_connect((char *)d[0], d[1], d[2], &why)
          : p == P_TLS    ? tls_connect((char *)d[0], d[1], d[2], &why)
          : p == P_LISTEN ? tcp_listen(d[0], &why)
          : p == P_ACCEPT ? tcp_accept((int)*d++, &why)
                          : 0;
    if (p == P_RECV) {
        n = tcp_recv((int)d[0], d[1], to, room_at(to), &why);
        d++;
    } else if (p == P_SEND) {
        why = tcp_send((int)d[0], (char *)d[1], (size_t)d[2]);
        d++;
    }
    if (why) bytes_to(pc[1], L, why, n = strlen(why));
    d[0] = why ? nos : oks;
    if (why || p == P_RECV) {
        d[1] = (I)to;
        d[2] = (I)n;
        L[pc[1]] = to + n;
    } else d[1] = v;
    pc += 4;
    NEXT;
}
#endif
Z_FILL:
    at_pc = pc;
    fill_rect(&F(1));
    pc += 2;
    NEXT;
Z_PLAY: {
    I *d = &F(1);
    at_pc = pc;
    TEST(reads(d[1], d[2]); played(d[0], (char *)d[1], d[2]);) play(d[0], (char *)d[1], d[2]);
    pc += 2;
    NEXT;
}
Z_QUEUED:
    F(1) = queued();
    pc += 2;
    NEXT;
/* in a word of the prelude, it fails at the nearest call outside. Z_CALL is 5 long */
Z_FAIL: {
    int at = places[pc - code];
    for (int k = nc; !at && k;) at = places[cs[--k].pc - 5 - code];
    head(at);
    if (pc[2]) fputs("fail got ", stderr);
    fwrite((void *)F(1), 1, (size_t)fp[pc[1] + 1], stderr);
    fputc('\n', stderr);
    point(at);
    exit(1);
}
Z_MARK: {
    I *s = &F(1);
    for (unsigned m = (unsigned)pc[2]; m; m &= m - 1) *s++ = (I)L[__builtin_ctz(m)];
    pc += 3;
    NEXT;
}
Z_REWIND: {
    I *s = &F(1);
    for (unsigned m = (unsigned)pc[2]; m; m &= m - 1) {
        char **t = &L[__builtin_ctz(m)], *to = (char *)*s++;
        if (*t > high_[t - top_]) high_[t - top_] = *t;
        TEST(at_pc = pc; if (*t < to) die("a release went up: a bug in slap");
            memset(to, 0xbd, (size_t)(*t - to)); if (ends[t - top_] > to) ends[t - top_] = to;)
        *t = to;
    }
    pc += 3;
    NEXT;
}
Z_CALL: {
    Fn *f = fns[pc[1]];
    I *nf = fp + fns[pc[4]]->frame, *ar = &F(2);
    if (nc == 1000000)
        at_pc = pc, die("'%s: %d calls are open, which is the most. A word calls itself too deep",
                        syms[f->b->sym], nc);
    if (nf + f->frame + 600 > stack + STACK_WORDS)
        at_pc = pc,
        die("'%s needs %d words of the stack, and %lld of %lld are left with %d calls open",
            syms[f->b->sym], f->frame + 600, (long long)(stack + STACK_WORDS - nf),
            (long long)STACK_WORDS, nc);
    for (int i = 0; i < f->win; i++) nf[i] = ar[i];
    cs[nc].f = f;
    cs[nc].to = ar;
    cs[nc].pc = pc + 5;
    cs[nc].fp = fp;
    cs[nc++].L = L;
    L += pc[3];
    fp = nf;
    pc = code + f->start;
    NEXT;
}
Z_RET:
    nc--;
    for (int i = 0, n = cs[nc].f->wout; i < n; i++) cs[nc].to[i] = fp[i];
    pc = cs[nc].pc;
    fp = cs[nc].fp;
    L = cs[nc].L;
    NEXT;
Z_HALT:
    return 0;
Z_STEP:
    if (ticked) charge();
    was.pc = pc;
    was.nc = nc;
    was.cs = cs;
    goto *real[*pc];
}

/* read only when the program may open a window */
static const char *PRELUDE_WINDOW = "(=c 0 0 1000000 1000000 c rect) =clear  (=f (event {'ok (f "
                                    "apply true) 'no (drop false)} case) () while) =events\n";
/* NOTE: A word here is a verb where it can be, since names never shadow. Alternative: nouns like
 * size. Each is then taken from every program. */
static const char *PRELUDE =
    /* clang-format off */
    "(=x) =drop  (=x x x) =dup  (false eq) =not  (swap lt) =gt  (swap ge) =le  (eq not) =neq\n"
    "(1 add) =inc  (1 sub) =dec  (=b =a a b lt (b) (a) if) =max\n"
    "(=b =a a b lt (a) (b) if) =min  (=hi =lo lo max hi min) =clamp\n"
    /* what is left at the end is a zero, which loses its minus, the least int, or a nan */
    "(=x x neg =y {(x y lt) (y) (y x lt) (x) (y x sub x add)} if) =abs\n"
    "(=x {(x 0 lt) (-1) (0 x lt) (1) (0)} if) =sign\n"
    /* C's division, which rounds toward 0. div leaves a rest that is never negative */
    "(=b =a a b div a 0 lt a b mod 0 neq and (b sign add) () if) =quot\n"
    /* C's floor and round, down to the sign of a 0. 2^104 is the square of 2^52: a float past
       that has no fraction */
    "(=x x x mul 20282409603651670423947251286016.0 lt (x ftoi itof =whole {(x whole lt)\n"
    "  (whole 1.0 sub) (whole x lt) (whole) (x)} if) (x) if) =floor\n"
    "(=x x x mul 20282409603651670423947251286016.0 lt (x ftoi itof =whole x whole sub =rest\n"
    "  {(rest 0.5 ge) (whole 1.0 add) (-0.5 rest ge) (whole 1.0 sub) (whole 0.0 eq) (x 0.0\n"
    "  mul) (whole)} if) (x) if) =round\n"
    "(() if) =when  (=f =n 0 (dup n lt) (=i i f apply i inc) while drop) =for\n"
    /* a list or slots, which are values: count and peek leave what they look at, and so take a
       pile and a stack too */
    "(count swap drop) =len  (peek swap drop) =get  ((push) each) =append\n"
    "(=b =a pile (a append b append) build) =cat  (#ok) =ok  (#no) =no  ({} no) =none\n"
    "(=f {'ok (f apply) 'no (no)} case) =then  (=f {'ok () 'no (f apply)} case) =else\n"
    "(get (fail) else) =nth\n"
    /* print is show say, so it stops when stdout is closed */
    "(0 add show) =int-str  (1.0 mul show) =float-str\n"
    "(\"/dev/stdout\" swap write (fail) else drop) =out  (\"\\n\" cat out) =say\n"
    "(show say) =print  (() (\"assertion failed: expected true, got false\" fail) if) =assert\n"
    /* ['a 'a]: what a program got, and what it should be */
    "(=want =got got want eq () (\"expect: \" {'expected want 'got got} show cat fail) if)\n"
    "  =expect\n"
    "(=f =xs pile (xs (f apply push) each) build) =map\n"
    "(=f =xs pile (xs (=x x f apply (x push) when) each) build) =filter\n"
    /* ('i let 'x let ...) each-at: each element, and its place above it. xs (f) i edit-at: the
       element there, as edit for a field */
    "(=f =xs 0 xs (swap =i i f apply i inc) each drop) =each-at\n"
    "(=i =f i peek (fail) else f apply i put (fail) else drop) =edit-at\n"
    "(=xs pile (xs append) build) =list  (0 swap (add) each) =sum\n"
    "(=xs xs len =n pile (n (=i xs n i sub dec get (fail) else push) for) build) =reverse\n"
    "(=b =a pile (a (dup b lt) (=i i push i inc) while drop) build) =range\n"
    /* at most n elements, as many as there are */
    "(=n =xs xs 0 n xs len min slice) =take\n"
    "(=n =xs xs len =size xs n size min size slice) =skip  (=p p len take p eq) =starts-with\n"
    "(=p =xs xs xs len p len sub 0 max skip p eq) =ends-with\n"
    /* where the second list first starts in the first */
    "(=what =in what len =n in len n sub =last 0 (dup last le (dup in swap dup n add slice\n"
    "  what neq) (false) if) (inc) while dup last gt (drop none) (ok) if) =find\n"
    "(find {'ok (drop true) 'no (drop false)} case) =has\n"
    /* the parts between the places where the second list lies in the first: n + 1 parts for n
       places. join puts them together again */
    "(=sep =xs sep len =n n 0 eq\n"
    "  (\"split: expected a separator of at least 1 element, got none\" fail) when pile (0\n"
    "  true (dup) (drop =from xs from skip =rest rest sep find {'ok (=i rest i take push from\n"
    "  i add n add true) 'no (drop rest push 0 false)} case) while drop drop) build) =split\n"
    "(=sep =parts pile (parts (0 gt (sep) (sep 0 take) if swap =part append part append)\n"
    "  each-at) build) =join\n"
    /* NOTE: A merge sort in slap, whose body says whether one element goes before another.
       Alternative: qsort in C. It is some 20 times as fast on ints, and knows no other order.
       Two halves of one pile take turns as source and target, from runs of 1, 2, 4 ...
       elements. The right one goes first only when it must, so equal elements keep their
       order. */
    "(=before =xs xs len =n pile (xs append xs append 0 1 (dup n lt) (=w =from n from sub =to\n"
    "  0 (dup n lt) (=lo lo w add n min =mid mid w add n min =hi lo mid lo (dup hi lt) (=k =j\n"
    "  =i {(i mid ge) (false) (j hi ge) (true) (from i add peek (fail) else =a from j add\n"
    "  peek (fail) else =b b a before apply not)} if =left from left (i) (j) if add peek\n"
    "  (fail) else =v v to k add put (fail) else drop left (i inc j) (i j inc) if k inc)\n"
    "  while drop drop drop hi) while drop to w 2 mul) while drop swap) build =both =from\n"
    "  both from dup n add slice) =sort\n"
    /* the elements from one place to another of a pile or a stack that goes on changing: a new
       list */
    "(=b =a pile (a b pour) build) =copy-out\n"
    /* each element of a pile, a stack or slots, changed in place */
    "(=f count (=i i peek (fail) else f apply i put (fail) else drop) for) =update\n"
    /* splitmix64 (Steele, Lea & Flood 2014): a seed and n give the next seed and a number from
       0 to n - 1. Not for secrets. NOTE: The seed is a value of the program. Alternative: a
       primitive that hides it. A run could then not be repeated. */
    "(=n n 1 lt (\"random: expected at least 1, got \" n int-str cat fail) when\n"
    "  -7046029254386353131 add dup dup 30 shr 17179869183 band bxor -4658895280553007687 mul\n"
    "  dup 27 shr 137438953471 band bxor -7723592293110705685 mul dup 31 shr 8589934591 band\n"
    "  bxor 1 shr 9223372036854775807 band n mod) =random\n"
    /* [str str] [bool]: whether a read, a write or an ls failed, for this reason, because the
       path names no file. NOTE: read's 'no holds a text, as each parser's does, so then can
       join them. Alternative: a tag 'missing. Each read then needs a clause for it before a
       parser can follow. */
    "(=path =why false [\"No such file or directory\" \"Not a directory\"\n"
    "  \"File name too long\"] (=part why path \": \" cat part cat eq or) each) =is-missing\n";
/* clang-format on */
static void loops(IR *r, void *p) {
    (void)p;
    if ((r->k != IR_WHILE && r->k != IR_EACH) || !r->at || !(touched(&r->x) | touched(&r->y)))
        return;
    int t = holds_top(r->k == IR_WHILE ? r->t : r->a, r->nres);
    const char *w = r->k == IR_WHILE ? "while" : "each";
    if (t >= 0)
        printf("%s: %s keeps what each turn makes, because its state holds %s\n", place(r->at), w,
            str_of(t));
    else if (!spare(&r->x, &r->y))
        printf("%s: %s keeps what each turn makes, because it stores a list or a ref into a pile "
               "from outside\n",
            place(r->at), w);
}
#ifdef __EMSCRIPTEN__
#define PROGRAM fopen(PROGRAM_FILE, "rb") /* the Makefile embeds it and what it imports */
static char *own_path(void) { return realpath(PROGRAM_FILE, NULL); }
static void turn(void) {
    if (!vm()) {
        emscripten_cancel_main_loop();
        exit(0);
    }
}
#else
#define PROGRAM stdin
/* where the file on stdin is, or NULL for a pipe or a terminal */
static char *own_path(void) {
    struct stat st;
    char p[PATH_MAX];
    if (fstat(0, &st) || !S_ISREG(st.st_mode) || !st.st_nlink)
        return NULL; /* zsh gives a heredoc as a file in /tmp that has no name any more */
#ifdef F_GETPATH
    if (fcntl(0, F_GETPATH, p) < 0) return NULL;
#else
    ssize_t n = readlink("/proc/self/fd/0", p, sizeof p - 1);
    if (n <= 0) return NULL;
    p[n] = 0;
#endif
    return *p == '/' ? strdup(p) : NULL;
}
#endif
static void stdout_check(void) {
    fflush(stdout);
    if (out_failed()) {
        fprintf(stderr, "cannot write to stdout: %s\n", strerror(out_failed()));
        _exit(1);
    }
}
/* ---- from the text to the code ----
   A file is planned and written at once, and a shell's line after the places before it: each of the
   two passes goes on from where it was. */
static struct {
    Bind *env;
    int cur;
    U used;
} seen[2];
static Fn top_fn;
static int planned = 1; /* the words with an effect before this one are written */
static void plan_text(const char *from) {
    src = from;
    Nodes l = parse(0);
    for (elab = 0; elab < 2; elab++) {
        cur = seen[elab].cur;
        used = seen[elab].used;
        walked = low = dead = 0;
        out = &fns[0]->ir;
        for (int i = 0; i < l.n; i++) walk1(&l.v[i], &seen[elab].env);
        if (!shell_) bodies(seen[elab].env, NULL);
        seen[elab].cur = cur;
        seen[elab].used = used;
    }
    elab = 1;
    fns[0]->s1 = cur;
}
static void plan_user(size_t from) {
    no_nul(from);
    plan_text(text + from);
}
static void write_text(void) {
    for (int i = 0; i < nfns; i = i ? i + 1 : planned) {
        Fn *f = fns[i];
        if (i) {
            instn = i;
            planning = f->b;
            settled = nty;
            used = 0;
            dead = low = 0;
            cur = snil;
            for (int k = 0; k < f->nin; k++) push(f->in[k]);
            f->s0 = cur;
            out = &f->ir;
            user_at = f->b->at;
            walk(f->b->body, f->b->env);
            int s = snil;
            for (int k = 0; k < f->nout; k++) s = mk(S_EXT, s, f->out[k]);
            want(cur, s, syms[f->b->sym]);
            f->s1 = s;
            f->frees = holds_top(s, f->nout) < 0;
            settled = instn = 0;
        }
        each_ir(&f->ir, number, NULL);
        each_ir(&f->ir, resolve, NULL);
    }
    do {
        carried = 0;
        for (carry_in = 0; carry_in < nfns; carry_in++) each_ir(&fns[carry_in]->ir, carry, NULL);
    } while (carried);
    for (int ch = 1; ch;) {
        ch = 0;
        for (int i = 0; i < nfns; i++) {
            int m = fns[i]->stacks;
            each_ir(&fns[i]->ir, need, &m);
            if (m != fns[i]->stacks) {
                fns[i]->stacks = m;
                ch = 1;
                if (m > LANES) too_deep(i);
            }
        }
    }
    if (show_) {
        for (int i = 0; i < nfns; i++) each_ir(&fns[i]->ir, loops, NULL);
        printf("stacks: %d\n", fns[0]->stacks);
    }
    write_fn(fns[0], 0);
    int gmx = mx, gloc = nloc;
    for (; planned < nfns; planned++) write_fn(fns[planned], planned);
    mx = gmx;
    nloc = gloc;
}
static void make_stacks(void) {
    size_t lb = LANE_BYTES + GUARD;
    top_ = calloc(LANES + 1, sizeof *top_);
    high_ = calloc(LANES + 1, sizeof *high_);
#ifdef __EMSCRIPTEN__
    lanes = malloc((size_t)fns[0]->stacks * lb + 8);
    stack = malloc(STACK_WORDS * 8);
    if (!lanes || !stack)
        err("this program needs %d stacks of %d MB, and the browser refused the memory",
            fns[0]->stacks, LANE_MB);
    for (int i = 0; i < fns[0]->stacks; i++) top_[i] = high_[i] = lanes + (size_t)i * lb;
#else
    lanes = mmap(NULL, LANES * lb, PROT_NONE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
    if (lanes == MAP_FAILED) err("can't reserve the stacks");
    for (int i = 0; i < LANES; i++) {
        mprotect(lanes + (size_t)i * lb, LANE_BYTES, PROT_READ | PROT_WRITE);
        top_[i] = high_[i] = lanes + (size_t)i * lb;
    }
    stack = mmap(NULL, STACK_WORDS * 8, PROT_READ | PROT_WRITE,
        MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
#endif
    held.cs = malloc(sizeof(Call) * 1000000);
}
static void start(void) { held = (Vm){code + fns[0]->start, stack, top_, held.cs, 0}; }
#ifndef __EMSCRIPTEN__
/* ---- the shell ----
   NOTE: A fork before each line holds the state before it, and goes on when the line fails.
   Alternative: undo what the line did, in the same process. That takes a copy of the stack and a
   rule for each kind of thing that a line can change. What a line wrote or sent stays done. */
/* What a line leaves has the type it has at its end, as at the end of a program, so the next line
 * can't change how it lies in memory */
static void settle(int t);
static void settle_row(int r) {
    r = find(r);
    Ty x = ty[r];
    if (x.k == T_VAR) ty[r].to = rnil;
    else if (x.k == R_EXT) {
        settle(x.a);
        settle_row(x.b);
    }
}
static void settle(int t) {
    step();
    t = find(t);
    Ty x = ty[t];
    if (own(t)) {
        if (x.b) settle(x.b);
        return;
    }
    switch (x.k) {
    case T_VAR: ty[t].to = x.flags & NUM ? tint : tunit; break;
    case T_REC:
    case T_TAG: settle_row(x.a); break;
    case S_EXT:
        settle(x.a);
        settle(x.b);
        break;
    case T_SEQ:
    case T_REF:
        settle(x.a);
        if (ty[find(x.b)].k == T_VAR) ty[find(x.b)].to = done;
        break;
    default: break;
    }
}
static void show_left(int s) {
    s = find(s);
    if (ty[s].k != S_EXT) return;
    show_left(ty[s].a);
    int t = find(ty[s].b), at = end(ty[s].a);
    if (ty[find(ty[s].a)].k == S_EXT) putchar(' ');
    if (ty[t].k == T_FN) fputs("(...)", stdout);
    else if (ty[t].k == T_SOCK) printf("socket");
    else prt(t, stack + at, 1);
}
static void show_stack(void) {
    if (ty[find(seen[1].cur)].k == S_NIL) fputs("(empty)", stdout);
    else show_left(seen[1].cur);
    putchar('\n');
    fflush(stdout);
}
static volatile sig_atomic_t in_line;
static void stopped(int s) {
    (void)s;
    if (in_line) {
        if (write(2, "\n-- stopped\n", 12) < 0) _exit(2);
        _exit(1);
    }
}
static int shell(void) {
    /* This process only waits for the last of the others, which says how the last line went. The
     * terminal's own shell watches this one */
    int all[2], held_[2];
    char last = 1;
    if (pipe(all)) err("the shell can't start: %s", strerror(errno));
    pid_t kid = fork();
    if (kid < 0) err("the shell can't start: %s", strerror(errno));
    if (kid) {
        signal(SIGINT, SIG_IGN);
        signal(SIGCHLD, SIG_IGN);
        close(all[1]);
        while (read(all[0], &last, 1) > 0) {}
        return last;
    }
    close(all[0]);
    catch_faults();
    last = 0;
    struct sigaction sa = {0};
    sa.sa_handler = stopped;
    sigaction(SIGINT, &sa, NULL);
    shell_ = 1;
    write_text();
    start();
    vm();
    char *line = NULL;
    size_t cap = 0;
    for (;;) {
        fputs("> ", stdout);
        fflush(stdout);
        ssize_t len = getline(&line, &cap, stdin);
        if (len < 0 && errno == EINTR && !feof(stdin)) {
            clearerr(stdin);
            putchar('\n');
            continue;
        }
        if (len < 0) break;
        size_t from = ntext;
        add_text(line, (size_t)len);
        if (pipe(held_)) err("the shell can't keep what it has: %s", strerror(errno));
        in_line = 1;
        pid_t before = fork();
        if (before < 0) err("the shell can't keep what it has: %s", strerror(errno));
        if (!before) {
            signal(SIGINT, SIG_IGN);
            close(held_[1]);
            ssize_t got;
            while ((got = read(held_[0], &last, 1)) < 0 && errno == EINTR) {}
            if (got) _exit(0);
            close(held_[0]);
            catch_faults();
            in_line = 0;
            sigaction(SIGINT, &sa, NULL);
            last = 1;
            show_stack();
            continue;
        }
        close(held_[0]);
        user_at = 0;
        Bind *b0 = seen[0].env, *b1 = seen[1].env;
        fns[0]->ir = (IRs){0};
        fns[0]->s0 = seen[1].cur;
        plan_user(from);
        if (!dead)
            for (int k = 0; k < 2; k++) {
                settle(seen[k].cur);
                for (Bind *b = seen[k].env; b != (k ? b1 : b0); b = b->next)
                    if (b->var) settle(b->var->t);
            }
        write_text();
        start();
        vm();
        at_pc = NULL;
        show_stack();
        if (write(held_[1], "", 1) != 1) err("the shell can't go on: %s", strerror(errno));
        close(held_[1]);
        waitpid(before, NULL, 0);
        in_line = 0;
        last = 0;
    }
    putchar('\n');
    fflush(stdout);
    if (write(all[1], &last, 1) != 1) err("the shell can't end: %s", strerror(errno));
    return last;
}
#endif
int main(int argc, char **argv) {
    atexit(stdout_check);
#ifndef __EMSCRIPTEN__
    cstack = __builtin_frame_address(0);
    catch_faults();
    signal(SIGXFSZ, SIG_IGN); /* a write past a file size limit then fails, and write says so */
#endif
#ifdef SLAP_SDL
    windows = 1;
#endif
    /* a flag stands before the program's own arguments, which may start with -- too */
    int a = 1, check = 0;
    for (; a < argc && !strncmp(argv[a], "--", 2); a++) {
        if (!strcmp(argv[a], "--show")) show_ = 1;
        else if (!strcmp(argv[a], "--headless")) headless = windows = 1;
        else if (!strcmp(argv[a], "--check")) check = windows = 1;
        else if (!strcmp(argv[a], "--profile")) profile = 1;
        else {
            fprintf(stderr,
                "unknown flag: %s\nusage: slap [--check] [--headless] [--profile] [--show] "
                "[args...] < file.slap\n",
                argv[a]);
            return 1;
        }
    }
    gargc = argc - a;
    gargv = argv + a;
    sym("");
    int np = 0;
    for (int i = 1; prim_names[i]; i++) {
        int s = sym(prim_names[i]);
        if (s >= np) np = s + 1;
    }
    prim_of = calloc((size_t)np, sizeof(int));
    cprim = np;
    for (int i = 1; prim_names[i]; i++) prim_of[sym(prim_names[i])] = i;
    tint = mk(T_INT, 0, 0);
    tbool = mk(T_BOOL, 0, 0);
    tflt = mk(T_FLT, 0, 0);
    tsym = mk(T_SYM, 0, 0);
    tbyte = mk(T_BYTE, 0, 0);
    tsock = mk(T_SOCK, 0, 0);
    tlisten = mk(T_SOCK, 1, 0);
    snil = mk(S_NIL, 0, 0);
    rnil = mk(R_NIL, 0, 0);
    done = mk(ID_DONE, 0, 0);
    far = mk(ID_DONE, 0, 0);
    self_ = mk(T_RIGID, 0, 0);
    tunit = mk(T_REC, rnil, 0);
#ifndef __EMSCRIPTEN__
    int by_line = isatty(0) && !check;
    if (by_line && profile) {
        fputs("--profile expects a program on stdin, and this is a terminal. Run slap --profile < "
              "file.slap\n",
            stderr);
        return 1;
    }
    if (by_line && !headless) windows = 0;
#endif
    fns = malloc(sizeof *fns);
    fns[0] = &top_fn;
    nfns = 1;
    top_fn.s0 = seen[0].cur = seen[1].cur = snil;
    plan_text(PRELUDE);
    if (windows) plan_text(PRELUDE_WINDOW);
    prelude_on = 0;
    for (int k = 0; k < 2; k++) language[k] = seen[k].env;
    files = calloc(1, sizeof *files);
    nfiles = 1;
    files[0].open = 1;
    files[0].path = own_path();
#ifndef __EMSCRIPTEN__
    if (by_line) {
        make_stacks();
        return shell();
    }
#endif
    add_text("", 0);
    slurp(PROGRAM, "the program");
    plan_user(0);
    own_piles(cur, 0, 0, "the program");
    write_text();
    if (show_)
        for (int i = 1; i < nfiles; i++) printf("imports %s\n", shown_path(i));
    if (check) {
        fprintf(stderr, "type check passed\n");
        return 0;
    }
    make_stacks();
    if (profile) start_profile();
    start();
#ifdef __EMSCRIPTEN__
    if (vm()) emscripten_set_main_loop(turn, 0, 1);
#else
    vm();
#endif
    if (show_)
        for (int i = 0; i < fns[0]->stacks; i++)
            printf("stack %d held at most %zu bytes\n", i,
                (size_t)((high_[i] > top_[i] ? high_[i] : top_[i]) -
                         (lanes + (size_t)i * (LANE_BYTES + GUARD))));
    return 0;
}
