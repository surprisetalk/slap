/* timegm is outside POSIX: glibc and musl declare it under _DEFAULT_SOURCE,
   macOS under _DARWIN_C_SOURCE. */
#define _DEFAULT_SOURCE
#define _DARWIN_C_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <ctype.h>
#include <time.h>
#include <stdarg.h>
#include <dirent.h>
#include <unistd.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/resource.h>
#include <signal.h>
#include <limits.h>
#include <setjmp.h>
#include <locale.h>
#include <wchar.h>
#ifndef SLAP_WASM
#include <sys/socket.h>
#include <sys/time.h>
#include <poll.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netdb.h>
#include <arpa/inet.h>
#include <openssl/ssl.h>
#include <openssl/err.h>
#include <openssl/x509v3.h>
#endif
/* schellingb/TinySoundFont, MIT, with a local patch: vendor/readme.md names the commit. */
#define TSF_IMPLEMENTATION
/* tsf.h computes its field offsets as (T*)&((struct tsf_region*)0)->field - (T*)0, a hand-made
   offsetof that clang folds to a constant and warns about. */
#ifdef __clang__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wnull-pointer-subtraction"
#endif
#include "vendor/tsf.h"
#ifdef __clang__
#pragma clang diagnostic pop
#endif
#define STACK_MAX  2097152
#define SYM_MAX   4096
#define TOK_MAX   65536
/* VAL_TUPLE and every tag from VAL_BOX on own something: deep_free_values tests that range. */
/* VAL_REF: a bound list under the index code of its `get`, borrowed from the binding (VF_REF). No program sees one. */
typedef enum { VAL_INT, VAL_FLOAT, VAL_SYM, VAL_REF, VAL_XT, VAL_TUPLE, VAL_LIST, VAL_RECORD, VAL_TAGGED, VAL_BOX, VAL_DICT, VAL_PACK } ValTag;
typedef struct Frame Frame;
typedef void (*PrimFn)(Frame *env);
typedef struct Value {
    ValTag tag;
    uint32_t flags; /* VF_BINDS on a tuple header: its body makes names, so each run gets its own frame.
                       VF_LIST or VF_REC on a tuple header: it is a [...] or {...} literal's code, which runs where it
                       is written and leaves its values in one list or record. It is never pushed as a body.
                       Bits 8 and up on a tuple header: its index in body_starts, kept by every copy. */
    uint64_t loc;  // (fid<<56) | (line<<24) | col ; 0 = no location
    union {
        int64_t i; double f; uint32_t sym;
        struct { uint32_t sym; PrimFn fn; } xt;
        struct { uint32_t len; uint32_t slots; Frame *env; } compound;
        void *box;
        struct Value *ref; /* the header slot of the binding's value */
    } as;
} Value;
#define LOC_PACK(fid, line, col) \
    (((uint64_t)(fid) << 56) | (((uint64_t)(line) & 0xFFFFFFFFu) << 24) | ((uint64_t)(col) & 0xFFFFFFu))
#define LOC_FID(loc)  ((int)((loc) >> 56))
#define LOC_LINE(loc) ((int)(((loc) >> 24) & 0xFFFFFFFFu))
#define LOC_COL(loc)  ((int)((loc) & 0xFFFFFFu))
__attribute__((noreturn)) static void die(const char *fmt, ...);
typedef struct { char *key; int klen; Value *vals; int nvals; } DictEntry;
typedef struct DictData { DictEntry *entries; int cap; int len; } DictData;
static int is_compound(ValTag tag) { return tag == VAL_TUPLE || tag == VAL_LIST || tag == VAL_RECORD || tag == VAL_TAGGED; }
static int val_slots(Value v) {
    if (is_compound(v.tag)) {
        int s = (int)v.as.compound.slots;
        /* The checker makes this unreachable, but deleting it slows the 600 KB feed by 12%:
           the compiler then lays out val_slots' hot callers differently. */
        if (s < 1) die("corrupt value: compound with %d slots", s);
        return s;
    }
    return 1;
}
static char *sym_names[SYM_MAX];
static int sym_count = 0;
static uint32_t sym_intern(const char *name) {
    for (int i = 0; i < sym_count; i++)
        if (strcmp(sym_names[i], name) == 0) return (uint32_t)i;
    if (sym_count >= SYM_MAX) die("more than %d distinct names; SYM_MAX in slap.c sets the limit", SYM_MAX);
    sym_names[sym_count] = strdup(name);
    if (!sym_names[sym_count]) die("out of memory: %zu bytes for the name '%s'", strlen(name) + 1, name);
    return (uint32_t)sym_count++;
}
static const char *sym_name(uint32_t id) { return sym_names[id]; }
#define SRC_MAX 4
#define FID_PRELUDE 1
#define FID_BUILTIN 2
#define FID_STDIN   3
static const char *src_files[SRC_MAX] = { "<unknown>", "<prelude>", "<builtin>", "<stdin>" };
static char        *src_text[SRC_MAX]       = { 0 };
static const char **src_lines[SRC_MAX]      = { 0 };
static int          src_line_count[SRC_MAX] = { 0 };
/* Where the running code or the token being read came from; die() reports it. */
static uint64_t current_loc = LOC_PACK(FID_STDIN, 0, 0);
static void print_stack_summary(FILE *out);
static void store_source_lines(const char *src, int fid) {
    free(src_text[fid]); free(src_lines[fid]); /* the shell stores its whole history again for every line */
    src_text[fid] = strdup(src); if (!src_text[fid]) { fprintf(stderr, "slap: out of memory storing %zu bytes of source\n", strlen(src)); exit(1); }
    int count = 1; for (const char *p = src_text[fid]; *p; p++) if (*p == '\n') count++;
    src_lines[fid] = malloc((size_t)count * sizeof(char *)); src_line_count[fid] = 0;
    if (!src_lines[fid]) { fprintf(stderr, "slap: out of memory listing %d lines of source\n", count); exit(1); }
    char *p = src_text[fid];
    while (*p) { src_lines[fid][src_line_count[fid]++] = p; char *nl = strchr(p, '\n'); if (nl) { *nl = '\0'; p = nl + 1; } else break; }
}
static void print_source_line(FILE *out, int fid, int line, int col) {
    if (line==0) return;
    if (fid<0||fid>=SRC_MAX||!src_lines[fid]||line<1||line>src_line_count[fid]) { fprintf(out,"    (source unavailable)\n"); return; }
    const char *ln = src_lines[fid][line - 1]; size_t len = strlen(ln), from = 0, to = len, c0 = col > 0 ? (size_t)col - 1 : 0;
    if (len > 200) { from = c0 > 100 ? c0 - 100 : 0; if (from + 200 < len) to = from + 200; else from = len - 200;
        while (from < len && (ln[from] & 0xC0) == 0x80) from++; }
    fprintf(out, "    %4d| ", line); if (from) fprintf(out, "[%zu bytes cut] ", from);
    fwrite(ln + from, 1, to - from, out); if (to < len) fprintf(out, " [%zu bytes cut]", len - to); fputc('\n', out);
    if (col > 0) { fprintf(out, "          "); if (from) fprintf(out, "[%zu bytes cut] ", from); for (size_t i = from; i + 1 < (size_t)col; i++) if (i >= len || (ln[i] & 0xC0) != 0x80) fputc(i < len && ln[i] == '\t' ? '\t' : ' ', out);
        fprintf(out, "^^^\n"); }
}
static uint64_t user_loc;
/* Set while the shell runs a line: an error discards the line instead of ending the process. */
static jmp_buf *shell_jmp;
static int dying;
/* Error reports show at most this many elements per compound and 200 bytes per string; 0 means all. */
static int print_max;
/* The sockets the shell's line opened and still holds (fd+1), and those of earlier lines it closed
   (-(fd+1)). A kept line closes the second kind and a discarded line the first, so each socket on the
   restored stack stays open. */
static int *shell_socks, shell_socks_n, shell_socks_cap;
static void shell_sock(int ev) {
    if (shell_socks_n == shell_socks_cap) { shell_socks_cap = shell_socks_cap ? 2*shell_socks_cap : 16;
        shell_socks = realloc(shell_socks, (size_t)shell_socks_cap * sizeof *shell_socks);
        if (!shell_socks) die("shell: out of memory noting %d sockets", shell_socks_cap); }
    shell_socks[shell_socks_n++] = ev;
}
__attribute__((noreturn))
static void die(const char *fmt, ...) {
    if (LOC_FID(current_loc) == FID_PRELUDE && user_loc) current_loc = user_loc;
    int fid = LOC_FID(current_loc), line = LOC_LINE(current_loc), col = LOC_COL(current_loc);
    const char *f = src_files[fid];
    va_list ap; va_start(ap, fmt);
    if (col > 0) fprintf(stderr, "\n-- ERROR %s:%d:%d ", f, line, col);
    else if (line) fprintf(stderr, "\n-- ERROR %s:%d ", f, line);
    else fprintf(stderr, "\n-- ERROR %s ", f);
    int hl = 10+(int)strlen(f)+10; for(int i=hl;i<60;i++) fputc('-',stderr);
    fprintf(stderr, "\n\n    "); vfprintf(stderr, fmt, ap); fprintf(stderr, "\n\n");
    print_source_line(stderr, fid, line, col); va_end(ap);
    if (!dying) { dying = 1; print_stack_summary(stderr); fprintf(stderr, "\n"); }
    if (shell_jmp) { dying = 0; print_max = 0; longjmp(*shell_jmp, 1); }
    exit(1);
}
static void *xalloc(size_t n, const char *what) { void *p = calloc(1, n ? n : 1); if (!p) die("out of memory: %zu bytes for %s", n, what); return p; }
static Value stack[STACK_MAX];
static int sp = 0;
static char **cli_args=NULL; static int cli_argc=0;
static int headless_mode=0;
static void spush(Value v) { if (sp >= STACK_MAX) die("stack overflow: all %d value slots are in use. Recursion that leaves values behind, or one value this large, fills it.", STACK_MAX); stack[sp++] = v; }
/* Room for n more slots on the stack, or die naming who needed them. */
static void stack_room(int n, const char *who) {
    if (sp + n > STACK_MAX) die("%s: stack overflow: this needs %d more value slots, but only %d of %d are free. One value this large, or recursion that leaves values behind, fills the stack; read a large input in parts.", who, n, STACK_MAX - sp, STACK_MAX);
}
static Value spop(void) { return stack[--sp]; }
static Value speek(void) { return stack[sp - 1]; }
#define VCPY(d,s,n) memcpy(d,s,(n)*sizeof(Value))
#define SPUSH(src,n) do{ if(sp+(int)(n)>STACK_MAX) die("stack overflow: %d of %d value slots are in use and this pushes %d more.\n" \
    "  The operand stack is a fixed array. A list being built one element at a time sits on it,\n" \
    "  so a single value near this size is enough to fill it.", sp, STACK_MAX, (int)(n)); \
    VCPY(&stack[sp],src,n);sp+=(n);}while(0)
#define MKVAL(t) Value v={0};v.tag=t
#define VF_BINDS 1u
#define VF_LIST 2u
#define VF_REC 4u
/* On a tuple header, or on a `{clauses} case` record built when the program is read: its run holds a
   string literal, whose block each pushed copy counts. */
#define VF_PACK 8u
/* On a word in a body: `'k at` or `3 at` comes next, or a name for the 3. After dup, over or a bound value's name, eval_run reads the
   part in place. The words stay in the body, so a program sees no difference. A marked dup or over has no fn, so
   eval_run tests the mark only where it looks up a name. */
#define VF_AT 16u
/* On a bound value's name in a body: a list that only a later `get` in the body reads (ty_borrows), so
   the name pushes a VAL_REF, not a copy. The words stay in the body, as with VF_AT. */
#define VF_REF 64u
/* On a tuple header: the tests and branches of `{...} if`, which runs them where they are written. */
#define VF_COND 32u
static Value val_int(int64_t i){MKVAL(VAL_INT);v.as.i=i;return v;}
static Value val_float(double f){MKVAL(VAL_FLOAT);v.as.f=f;return v;}
static Value val_sym(uint32_t s){MKVAL(VAL_SYM);v.as.sym=s;return v;}
static Value val_xt(uint32_t s,PrimFn fn){MKVAL(VAL_XT);v.as.xt.sym=s;v.as.xt.fn=fn;return v;}
static Value val_compound(ValTag tag,uint32_t len,uint32_t slots){MKVAL(tag);v.as.compound.len=len;v.as.compound.slots=slots;v.as.compound.env=NULL;return v;}
/* A list of ints or floats is one slot that points to a Pack; only an empty one may be a VAL_LIST. Ints that all
   fit 0-255 may take a byte each, so a string is as large as its text; a program never sees which kind a list
   has. Copies share the block and count it in refs, and a word that writes takes a block of its own first
   (pack_room), so a copy costs one slot and a write to an unshared list costs one element.
   NOTE: Share the block and copy on write. Alternative: one owner, as a dict has. It needs no count, but each lookup of a
   bound list and each read of a record's field then copies the list. */
typedef enum { PK_BYTE, PK_INT, PK_FLOAT } PackKind;
typedef struct { int len, cap, refs; PackKind kind; int64_t w[]; } Pack;
#define PACK(v) ((Pack*)(v).as.box)
#define PACK_B(p) ((unsigned char*)(p)->w)
#define PACK_F(p) ((double*)(p)->w)
/* The most bytes one list's elements take. A longer one is refused rather than grown. */
#define PACK_MAX (1 << 30)
static int pack_size(PackKind k) { return k == PK_BYTE ? 1 : 8; }
static Pack *pack_alloc(PackKind kind, int64_t cap) {
    int64_t max = PACK_MAX / pack_size(kind);
    if (cap > max) { if (kind == PK_BYTE) die("a string of %lld bytes is past the %lld-byte limit", (long long)cap, (long long)max);
        die("a list of %lld numbers is past the limit of %lld", (long long)cap, (long long)max); }
    Pack *p = malloc(sizeof(Pack) + (size_t)(cap ? cap : 1) * (size_t)pack_size(kind));
    if (!p) die("out of memory for a list of %lld elements", (long long)cap);
    p->len = 0; p->cap = (int)cap; p->refs = 1; p->kind = kind; return p;
}
static void pack_drop(Pack *p) { if (--p->refs == 0) free(p); }
/* n elements of p from i, as a new block; the caller keeps its hold on p. */
static Pack *pack_slice(const Pack *p, int i, int n, int64_t cap) {
    size_t z = (size_t)pack_size(p->kind); Pack *q = pack_alloc(p->kind, cap);
    memcpy(q->w, PACK_B(p) + (size_t)i * z, (size_t)n * z); q->len = n; return q;
}
static Value pack_value(Pack *p) { MKVAL(VAL_PACK); v.as.box = p; return v; }
/* The block of the list at v, for a word to write, with room for need elements: a copy when another value shares it.
   v points to it before anything else can die, so an error report never reads a block that moved. */
static Pack *pack_room(Value *v, int64_t need) {
    Pack *p = PACK(*v); int64_t cap = need, max = PACK_MAX / pack_size(p->kind);
    if (need > p->cap) { cap = 2*(int64_t)p->cap; if (cap < 16) cap = 16; if (cap > max) cap = max; if (cap < need) cap = need; }
    if (p->refs > 1) { Pack *q = pack_slice(p, 0, p->len, cap); p->refs--; *v = pack_value(q); return q; }
    if (need <= p->cap) return p;
    if (cap > max) pack_alloc(p->kind, cap); /* names the limit */
    Pack *q = realloc(p, sizeof(Pack) + (size_t)cap * (size_t)pack_size(p->kind)); if (!q) die("out of memory growing a list to %lld elements", (long long)cap);
    q->cap = (int)cap; *v = pack_value(q); return q;
}
static Value pack_get(const Pack *p, int64_t i) { return p->kind == PK_BYTE ? val_int(PACK_B(p)[i]) : p->kind == PK_INT ? val_int(p->w[i]) : val_float(PACK_F(p)[i]); }
static int64_t pack_int(const Pack *p, int64_t i) { return p->kind == PK_BYTE ? PACK_B(p)[i] : p->w[i]; }
/* Writes v at i < cap of a block pack_room gave, which may move: an int past 255 makes a block of bytes one of ints. */
static Pack *pack_put(Pack *p, int64_t i, Value v) {
    if (p->kind == PK_BYTE && (uint64_t)v.as.i > 255) {
        int64_t max = PACK_MAX / pack_size(PK_INT), need = i < p->len ? p->len : i + 1;
        Pack *q = pack_alloc(PK_INT, need > max ? need : p->cap > max ? max : p->cap); q->len = p->len;
        for (int k = 0; k < p->len; k++) q->w[k] = PACK_B(p)[k];
        pack_drop(p); p = q; }
    if (p->kind == PK_BYTE) PACK_B(p)[i] = (unsigned char)v.as.i; else if (p->kind == PK_INT) p->w[i] = v.as.i; else PACK_F(p)[i] = v.as.f;
    return p;
}
static Value pack_bytes(const unsigned char *src, size_t n) { Pack *p = pack_alloc(PK_BYTE, (int64_t)n); if (n) memcpy(PACK_B(p), src, n); p->len = (int)n; return pack_value(p); }
typedef enum {
    TOK_INT, TOK_FLOAT, TOK_SYM, TOK_WORD, TOK_STRING,
    TOK_LPAREN, TOK_RPAREN, TOK_LBRACKET, TOK_RBRACKET, TOK_LBRACE, TOK_RBRACE
} TokTag;
typedef struct {
    TokTag tag;
    union { int64_t i; double f; uint32_t sym; struct { unsigned char *b; int len; } str; } as;
    int line;
    int col;
    int fid;
    int span; /* offset to the matching bracket; 0 for other tokens */
    int borrow; /* set by the checker on a bound name: ty_borrows */
} Token;
static Token tokens[TOK_MAX];
static int tok_count = 0;
static int tok_limit = TOK_MAX; /* the program's share of TOK_MAX: the prelude takes the rest */
static int word_char(char c) { return c && !isspace((unsigned char)c) && c!='(' && c!=')' && c!='[' && c!=']' && c!='{' && c!='}'; }
#define LEX_ADVANCE() do { if (*p == '\n') { line++; col = 1; } else { col++; } p++; } while (0)
static void lex(const char *src, int fid) {
    tok_count = 0; int line = 1; int col = 1; const char *p = src;
    static int open_at[TOK_MAX]; int depth = 0;
    while (*p) {
        if (*p == '\n') { line++; col = 1; p++; continue; }
        if (isspace((unsigned char)*p)) { col++; p++; continue; }
        if (p[0] == '-' && p[1] == '-') { while (*p && *p != '\n') { col++; p++; } continue; }
        if (tok_count >= tok_limit) { current_loc = LOC_PACK(fid, 0, 0); if (fid != FID_STDIN) die("a built-in source has more than %d tokens; the limit is TOK_MAX. Raise TOK_MAX.", tok_limit);
            if (shell_jmp) die("the shell's lines hold more than %d tokens, the most a program holds. Start a new session.", tok_limit);
            die("the program has more than %d tokens; the limit is %d (TOK_MAX minus %d for the prelude). Split the program.", tok_limit, tok_limit, TOK_MAX-tok_limit); }
        Token *t = &tokens[tok_count];
        t->line = line; t->col = col; t->fid = fid; current_loc = LOC_PACK(fid, line, col);
        t->span = 0;
        { static const char brackets[]="()[]{}"; static const TokTag btags[]={TOK_LPAREN,TOK_RPAREN,TOK_LBRACKET,TOK_RBRACKET,TOK_LBRACE,TOK_RBRACE};
          const char *bp=strchr(brackets,*p);
          if(bp){ int k=(int)(bp-brackets); t->tag=btags[k];
            if(k%2==0) open_at[depth++]=tok_count;
            else {
                if(!depth) die("line %d: `%c` closes nothing", line, *p);
                int o=open_at[--depth];
                if(tokens[o].tag!=btags[k-1]) die("line %d: `%c` closes the `%c` opened at line %d", line, *p, brackets[(tokens[o].tag-TOK_LPAREN)], tokens[o].line);
                tokens[o].span=tok_count-o; t->span=o-tok_count;
            }
            LEX_ADVANCE();tok_count++;continue;} }
        if (*p == '"') {
            LEX_ADVANCE();
            unsigned char *b = NULL; int len = 0, cap = 0;
            while (*p != '"') {
                if (!*p) die("string literal opened at line %d never closes: add the missing \"", t->line);
                int ch = (unsigned char)*p;
                if (*p == '\\') { LEX_ADVANCE();
                    switch (*p) { case 'n': ch='\n'; break; case 't': ch='\t'; break; case '\\': ch='\\'; break; case '"': ch='"'; break; case '0': ch=0; break;
                    case 0: die("string literal opened at line %d ends in a lone backslash", t->line);
                    default: die("string literal at line %d: unknown escape \\%c; the escapes are \\n \\t \\\\ \\\" \\0", t->line, *p); } }
                LEX_ADVANCE();
                if (len + 1 >= cap) { cap = cap ? cap*2 : 16; b = realloc(b, (size_t)cap); if (!b) die("string literal opened at line %d: out of memory at %d bytes", t->line, len); }
                b[len++] = (unsigned char)ch;
            }
            LEX_ADVANCE(); if (b) b[len] = 0;
            t->tag = TOK_STRING; t->as.str.b = b; t->as.str.len = len; tok_count++; continue;
        }
        for (const char *q = p; word_char(*q); q++) if (!strncmp(q, "\xef\xbb\xbf", 3))
            die("line %d: expected plain UTF-8, received a byte order mark (the bytes EF BB BF), which no editor shows. Save the file as UTF-8 without a byte order mark.", t->line);
        if (isdigit((unsigned char)*p) || (*p == '-' && isdigit((unsigned char)p[1]))) {
            const char *start = p; if (*p == '-') LEX_ADVANCE();
            while (isdigit((unsigned char)*p)) LEX_ADVANCE();
            if (*p == '.' && isdigit((unsigned char)p[1])) {
                LEX_ADVANCE();
                while (isdigit((unsigned char)*p)) LEX_ADVANCE();
                t->tag = TOK_FLOAT; t->as.f = strtod(start, NULL);
                if (!isfinite(t->as.f)) die("float literal at line %d does not fit in 64 bits: its magnitude is past 1.8e308", t->line);
                if (t->as.f == 0) for (const char *q = start; q < p; q++) if (*q >= '1' && *q <= '9')
                    die("float literal at line %d is too small for 64 bits: it reads as 0.0. Write 0.0 if you mean zero.", t->line);
            } else { errno = 0; t->tag = TOK_INT; t->as.i = strtoll(start, NULL, 10);
                if (errno == ERANGE) die("integer literal at line %d does not fit in 64 bits", t->line); }
            if (word_char(*p)) {
                const char *e = p; while (word_char(*e)) e++;
                die("`%.*s` at line %d starts like a number, but a number ends at a space or a bracket, and slap has no hex, "
                    "exponent or digit-separator syntax. Write a space after the number, or start the word with a letter.", (int)(e - start), start, t->line);
            }
            tok_count++; continue;
        }
        { int is_sym = *p == '\''; if (is_sym) LEX_ADVANCE();
          const char *start = p;
          while (word_char(*p)) LEX_ADVANCE();
          int len = (int)(p - start); char buf[256];
          if (is_sym && len == 0) die("expected a name right after the quote of a symbol literal, as in 'name; received a quote with no name. Write the name after the quote, or remove the quote.");
          if (len >= (int)sizeof(buf)) die("a %s is %d characters long; the limit is %d", is_sym ? "symbol" : "word", len, (int)sizeof(buf)-1);
          memcpy(buf, start, len); buf[len] = 0;
          t->tag = is_sym ? TOK_SYM : TOK_WORD; t->as.sym = sym_intern(buf); tok_count++;
        }
    }
    if (depth) { Token *o = &tokens[open_at[depth-1]]; current_loc = LOC_PACK(fid, o->line, o->col);
        die("line %d: `%c` is never closed", o->line, "([{"[(o->tag-TOK_LPAREN)/2]); }
}
static inline Value with_tok(Value v, const Token *t) {
    v.loc = LOC_PACK(t->fid, t->line, t->col);
    return v;
}
/* Each binding owns a heap block of its values. A trimmed binding keeps its
   block for the next binding made at that index. The checker refuses a `let` of a visible name,
   so a frame never binds a name twice and no binding is written while a word runs from it. */
/* word: bound from a body written right before `'name let`, so a lookup runs it; any other binding is a value. */
/* heap: the values hold a dict or a packed list, which the binding owns: a lookup copies a dict and counts a list, and the binding lets go of it. */
/* tuples: the values hold a tuple, whose frame a lookup's copy must count again. */
typedef struct Binding { uint32_t sym; int slots, cap, word, heap, tuples; Value *vals; } Binding;
/* Names are lexical: each run of a body that makes names gets its own frame, whose parent is the frame
   the body was made in. refs counts what keeps a frame: the run, the tuples that close over it (not
   the ones in its own bindings, which would keep it forever) and its child frames. At zero it frees
   its bindings and goes back to the pool. The global frame is never freed. */
struct Frame {
    struct Frame *parent; int bind_count, bind_cap;
    int refs;
    Binding *bindings;
    int32_t *hash; uint32_t hash_mask; /* binding index+1 by symbol; 0 is empty */
};
static Frame *global_frame, *frame_pool;
/* Symbols some frame other than the global one has bound: a lookup of any other symbol goes straight
   to the global frame, since no frame on the way can hold it. */
static uint8_t sym_local[SYM_MAX];
static Frame *frame_new(Frame *parent) {
    Frame *f = calloc(1, sizeof(Frame));
    if (!f) die("out of memory: cannot allocate a call frame");
    f->parent = parent; return f;
}
static void frame_ref(Frame *f) { if (f && f != global_frame) f->refs++; }
/* A frame of up to 16 names is scanned; a bigger one (the global frame) is hashed. */
static inline __attribute__((always_inline)) int frame_find(Frame *f, uint32_t sym) {
    if (!f->hash) { for (int i = f->bind_count-1; i >= 0; i--) if (f->bindings[i].sym == sym) return i; return -1; }
    for (uint32_t s = sym & f->hash_mask;; s = (s+1) & f->hash_mask) {
        int32_t e = f->hash[s]; if (!e) return -1;
        if (f->bindings[e-1].sym == sym) return e-1;
    }
}
static void hash_put(Frame *f, int bi) {
    uint32_t s = f->bindings[bi].sym & f->hash_mask;
    while (f->hash[s]) s = (s+1) & f->hash_mask;
    f->hash[s] = bi+1;
}
static void frame_grow(Frame *f) {
    int cap = f->bind_cap ? f->bind_cap*2 : 8;
    Binding *b = realloc(f->bindings, (size_t)cap*sizeof(Binding));
    if (!b) die("out of memory: cannot grow a frame to %d bindings", cap);
    memset(&b[f->bind_cap], 0, (size_t)(cap-f->bind_cap)*sizeof(Binding));
    f->bindings = b; f->bind_cap = cap;
    if (cap <= 16) return;
    int32_t *h = calloc((size_t)cap*4, sizeof(int32_t));
    if (!h) die("out of memory: cannot grow a frame to %d bindings", cap);
    free(f->hash); f->hash = h; f->hash_mask = (uint32_t)cap*4-1;
    for (int i = 0; i < f->bind_count; i++) hash_put(f, i);
}
static void deep_free_owned(Value *vals, int slots);
/* Most runs hold only ints and symbols: the scan stays inline until it meets a value that owns something. */
static inline __attribute__((always_inline)) void deep_free_values(Value *vals, int slots) {
    for(int i=0;i<slots;i++) if(vals[i].tag==VAL_TUPLE||vals[i].tag>=VAL_BOX){ deep_free_owned(vals+i,slots-i); return; }
}
static void frame_drop(Frame *f);
/* A binding's values leave: dicts it owns are freed and each tuple's frame loses a reference, except
   frame f's own tuples, which a binding in f holds weakly. Boxes are left alone: the checker refuses a
   binding of a box. */
static inline __attribute__((always_inline)) void binding_release(Frame *f, Binding *b) {
    if (!b->tuples && !b->heap) { b->slots = 0; return; }
    for (int i = 0; i < b->slots; i++) {
        Value *v = &b->vals[i];
        if (v->tag == VAL_TUPLE && v->as.compound.env != f) frame_drop(v->as.compound.env);
        else if (v->tag == VAL_PACK) pack_drop(PACK(*v));
        else if (v->tag == VAL_DICT) deep_free_owned(v, 1);
    }
    b->heap = 0; b->tuples = 0; b->slots = 0;
}
/* Drop bindings [n, bind_count). Newest first, so no probe chain is cut short. */
static void frame_trim(Frame *f, int n) {
    for (int i = f->bind_count-1; i >= n; i--) {
        binding_release(f, &f->bindings[i]);
        if (!f->hash) continue;
        uint32_t s = f->bindings[i].sym & f->hash_mask;
        while (f->hash[s] != i+1) s = (s+1) & f->hash_mask;
        f->hash[s] = 0;
    }
    f->bind_count = n;
}
static inline __attribute__((always_inline)) void frame_bind(Frame *f, uint32_t sym, Value *vals, int slots, int word) {
    if (f->bind_count == f->bind_cap) frame_grow(f);
    int bi = f->bind_count++; f->bindings[bi].sym = sym; if (f->hash) hash_put(f, bi);
    if (f != global_frame) sym_local[sym] = 1;
    Binding *b = &f->bindings[bi];
    if (slots > b->cap) {
        b->vals = realloc(b->vals, (size_t)slots*sizeof(Value));
        if (!b->vals) die("out of memory: cannot bind %d values to '%s", slots, sym_name(sym));
        b->cap = slots;
    }
    if (slots == 1) b->vals[0] = vals[0]; else VCPY(b->vals, vals, slots);
    b->slots = slots; b->word = word; b->heap = 0; b->tuples = 0;
    for (int i = 0; i < slots; i++) {
        if (b->vals[i].tag == VAL_TUPLE) {
            b->tuples = 1;
            /* a closure over f that f itself holds does not keep f */
            if (b->vals[i].as.compound.env == f && f != global_frame) f->refs--;
        } else if (b->vals[i].tag == VAL_DICT || b->vals[i].tag == VAL_PACK) b->heap = 1;
    }
}
/* A run that made names is over, or a closure over f is gone. A frame at zero waits on frames_waiting, linked
   through its parent field, and one loop trims the waiting frames: a trim in place would recurse through
   binding_release once per link of a closure chain. */
/* More frames than memory holds: only a cycle in the frame graph reaches it. */
#define FRAME_CHAIN_MAX 1000000000L
static Frame *frames_waiting; static int frames_busy;
static void frame_drop(Frame *f) {
    for (long hops = 0; f && f != global_frame; hops++) {
        if (hops > FRAME_CHAIN_MAX) die("frame_drop: expected a chain of parent frames to reach the global frame, but it ran past %ld links.\n"
                                        "  The frames form a cycle, which is an interpreter bug. Report the program.", hops);
        if (--f->refs > 0) break;
        Frame *p = f->parent; f->parent = frames_waiting; frames_waiting = f; f = p;
    }
    if (frames_busy || !frames_waiting) return;
    frames_busy = 1;
    for (long trimmed = 1; frames_waiting; trimmed++) {
        if (trimmed > FRAME_CHAIN_MAX) die("frame_drop: expected each frame to wait once to be freed, but %ld frames waited in one call.\n"
                                           "  A frame waited twice, which is an interpreter bug. Report the program.", trimmed);
        Frame *g = frames_waiting; frames_waiting = g->parent;
        frame_trim(g, 0);
        g->parent = frame_pool; frame_pool = g;
    }
    frames_busy = 0;
}
/* A run's frame that only the run holds goes straight back to the pool. Keep it noinline: inlined,
   it makes clang lay out eval_run's hot loop worse, and zoom.slap slows. */
__attribute__((noinline)) static void frame_end_run(Frame *f) {
    if(f->refs!=1||f->hash){ frame_drop(f); return; }
    Frame *p=f->parent;
    for(int i=f->bind_count-1;i>=0;i--) binding_release(f,&f->bindings[i]);
    f->bind_count=0; f->refs=0; f->parent=frame_pool; frame_pool=f;
    frame_drop(p);
}
static inline __attribute__((always_inline)) Binding *frame_lookup(Frame *f, uint32_t sym) {
    if (!sym_local[sym]) { int i = frame_find(global_frame, sym); return i >= 0 ? &global_frame->bindings[i] : NULL; }
    for (Frame *cur = f; cur; cur = cur->parent) {
        int i = frame_find(cur, sym);
        if (i >= 0) return &cur->bindings[i];
    }
    return NULL;
}
static void eval(Token *toks, int count, Frame *env, int run);
static void eval_body(Value *body, int slots, Frame *env);
static void eval_run(Value *body, int slots, Frame *ee);
/* Runs a tuple body: in a frame of its own when it makes names, so they are its own, and in ee
   otherwise. */
static inline void eval_in(Value *body, int slots, Frame *ee) {
    if(!(body[slots-1].flags&VF_BINDS)){ eval_run(body,slots,ee); return; }
    Frame *f=frame_pool; if(f) frame_pool=f->parent; else f=frame_new(NULL);
    f->parent=ee; f->refs=1; frame_ref(ee); eval_run(body,slots,f); frame_end_run(f);
}
/* Primitives by symbol id; the second table holds the fused `X must` variant. */
static PrimFn prim_fns[SYM_MAX], prim_must_fns[SYM_MAX];
static int64_t pop_int(void) { return spop().as.i; }
static double pop_float(void) { return spop().as.f; }
static uint32_t pop_sym(void) { return spop().as.sym; }
typedef struct { int base; int slots; } ElemRef;
static ElemRef compound_elem(Value *data, int total_slots, int len, int64_t index) {
    if (index < 0 || index >= len) { ElemRef ref = { -1, 0 }; return ref; }
    if (total_slots == len + 1) { ElemRef ref = { (int)index, 1 }; return ref; }
    int elem_end = total_slots - 1;
    for (int i = len - 1; i > index; i--) elem_end -= val_slots(data[elem_end - 1]);
    int sz = val_slots(data[elem_end - 1]);
    ElemRef ref = { elem_end - sz, sz }; return ref;
}
static ElemRef record_field(Value *data, int total_slots, int len, uint32_t key) {
    for (int i = len - 1, elem_end = total_slots - 1; i >= 0; i--) {
        int vsize = val_slots(data[elem_end - 1]), key_pos = elem_end - vsize - 1;
        if (data[key_pos].as.sym == key) { ElemRef ref = { key_pos + 1, vsize }; return ref; }
        elem_end = key_pos;
    }
    ElemRef ref = { -1, 0 }; return ref;
}
static int eval_depth = 0;
#define EVAL_DEPTH_MAX 10000
/* Set at startup: the stack limit less 1 MiB, which leaves room for die() to report, and at most 7 MiB. */
static long c_stack_max;
static char *c_stack_base = NULL;
static void c_stack_check(const char *what) {
    char probe; long used = !c_stack_base ? 0 : &probe > c_stack_base ? &probe - c_stack_base : c_stack_base - &probe;
    if(used > c_stack_max)
        die("C stack exhausted %s -- %ld KB used, limit %ld KB.\n"
            "  Each nested word call or nesting level keeps a C frame alive. Rewrite deep recursion\n"
            "  as a `while` loop, or flatten the data.", what, used/1024, c_stack_max/1024);
}
static void val_print(Value *data, int slots, FILE *out);
static int print_depth = 0;
/* An error report shows nesting this deep and elides the rest with `...`. */
#define PRINT_DEPTH_MAX 16
/* A record prints its keys as elements, so every compound prints n elements. */
static void print_elems(Value *data, int slots, int n, char open, char close, FILE *out) {
    int *st=malloc((size_t)(n+1)*sizeof(int)); if(!st) die("print: out of memory for %d elements", n);
    st[n]=slots-1; for(int i=n-1;i>=0;i--) st[i]=st[i+1]-val_slots(data[st[i+1]-1]);
    fputc(open,out);
    int shown=print_max&&n>print_max?print_max:n;
    for(int i=0;i<shown;i++){ if(i>0) fputc(' ',out); val_print(&data[st[i]],st[i+1]-st[i],out); }
    if(shown<n) fprintf(out," ...%d more",n-shown);
    fputc(close,out); free(st);
}
static void val_print_node(Value *data, int slots, FILE *out);
static void val_print(Value *data, int slots, FILE *out) {
    if (print_max && print_depth >= PRINT_DEPTH_MAX) { fputs("...", out); return; }
    if (!print_max) c_stack_check("printing a deeply nested value"); /* the error report runs on the deep stack that caused the error */
    print_depth++; val_print_node(data, slots, out); print_depth--;
}
/* The shortest of %.15g, %.16g and %.17g that reads back as f, with a point so it never reads as an int.
   NaN prints as nan whatever its sign: glibc prints a negative one as -nan, macOS as nan. */
static void float_text(char *b, size_t cap, double f) {
    if (isnan(f)) { snprintf(b, cap, "nan"); return; }
    for (int p = 15; p <= 17; p++) { snprintf(b, cap, "%.*g", p, f); if (strtod(b, NULL) == f) break; }
    if (!strpbrk(b, ".eni")) strncat(b, ".0", cap - strlen(b) - 1);
}
static void val_print_node(Value *data, int slots, FILE *out) {
    Value top = data[slots - 1];
    switch (top.tag) {
    case VAL_INT: fprintf(out, "%lld", (long long)top.as.i); break;
    case VAL_FLOAT: { char b[40]; float_text(b,sizeof b,top.as.f); fputs(b,out); break; }
    case VAL_SYM: fprintf(out, "'%s", sym_name(top.as.sym)); break;
    case VAL_REF: { int s = val_slots(*top.as.ref); val_print(top.as.ref - s + 1, s, out); break; }
    case VAL_XT: fprintf(out, "%s", sym_name(top.as.xt.sym)); break;
    case VAL_LIST: print_elems(data,slots,(int)top.as.compound.len,'[',']',out); break;
    case VAL_TUPLE: { const char *br=top.flags&VF_LIST?"[]":top.flags&(VF_REC|VF_COND)?"{}":"()"; print_elems(data,slots,(int)top.as.compound.len,br[0],br[1],out); break; }
    case VAL_RECORD: print_elems(data,slots,2*(int)top.as.compound.len,'{','}',out); break;
    case VAL_BOX: fprintf(out, "<box>"); break;
    case VAL_DICT: fprintf(out,"<dict:%d>",((DictData*)top.as.box)->len); break;
    case VAL_PACK: {
        Pack *p=PACK(top); int is_str=p->len>0&&p->kind!=PK_FLOAT;
        for(int i=0;is_str&&i<p->len;i++){ int64_t c=pack_int(p,i); if(c<32||c>126) is_str=0; }
        int most=is_str?200:print_max, shown=print_max&&p->len>most?most:p->len;
        fputc(is_str?'"':'[',out);
        for(int i=0;i<shown;i++) if(is_str) fputc((int)pack_int(p,i),out); else { Value e=pack_get(p,i); if(i) fputc(' ',out); val_print_node(&e,1,out); }
        if(is_str) fputc('"',out);
        if(shown<p->len) fprintf(out,is_str?" ...%d more bytes":" ...%d more",p->len-shown);
        if(!is_str) fputc(']',out);
        break; }
    case VAL_TAGGED: val_print(data,(int)top.as.compound.slots-1,out); fprintf(out," '%s tagged",sym_name(top.as.compound.len)); break;
    }
}
static void print_stack_summary(FILE *out) {
    print_max = 32; print_depth = 0;
    if (sp == 0) { fprintf(out, "\n    stack: (empty)\n"); return; }
    fprintf(out, "\n    stack (%d slot%s):\n", sp, sp==1?"":"s");
    int pos=sp, shown=0;
    while(pos>0&&shown<5){int s=val_slots(stack[pos-1]);pos-=s;fprintf(out,"      %d: ",shown);val_print(&stack[pos],s,out);fprintf(out,"\n");shown++;}
    if(pos>0){int rem=0;while(pos>0){pos-=val_slots(stack[pos-1]);rem++;}fprintf(out,"      ... %d more\n",rem);}
}
static DictEntry *dict_get(DictData *dd, const char *key, int klen);
static uint32_t S_HOLE;
/* A body that looks a name up at runtime: a word that is not a primitive. */
static int body_reads_names(Value *v, int slots) {
    for (int i = 0; i < slots; i++) if (v[i].tag == VAL_XT && !prim_fns[v[i].as.xt.sym]) return 1;
    return 0;
}
/* Two lists of numbers, packed or empty, whatever kind of block each has. */
static int pack_equal(Value a, Value b) {
    if (a.tag != VAL_PACK || b.tag != VAL_PACK) return !(a.tag == VAL_PACK ? PACK(a)->len : (int)a.as.compound.len) && !(b.tag == VAL_PACK ? PACK(b)->len : (int)b.as.compound.len);
    Pack *p = PACK(a), *q = PACK(b); if (p->len != q->len) return 0;
    if (p->kind == q->kind && p->kind != PK_FLOAT) return !memcmp(p->w, q->w, (size_t)p->len * (size_t)pack_size(p->kind));
    for (int i = 0; i < p->len; i++) { Value x = pack_get(p, i), y = pack_get(q, i); if (x.tag == VAL_FLOAT ? x.as.f != y.as.f : x.as.i != y.as.i) return 0; }
    return 1;
}
/* Structural equality, element by element: a record by its keys, whatever order they were written in, a
   dict by its entries, and a body by its code, and by the frame it closes over when it reads names. A
   compound's elements are read from its end, where each one's header gives its size. */
static int val_equal(Value *a, int aslots, Value *b, int bslots) {
    c_stack_check("while comparing a deeply nested value");
    Value atop = a[aslots - 1], btop = b[bslots - 1];
    if (atop.tag == VAL_PACK || btop.tag == VAL_PACK) return pack_equal(atop, btop);
    if (atop.tag != btop.tag) return 0;
    switch (atop.tag) {
    case VAL_INT: return atop.as.i == btop.as.i;
    case VAL_FLOAT: return atop.as.f == btop.as.f;
    case VAL_SYM: return atop.as.sym == btop.as.sym;
    case VAL_XT: return atop.as.xt.sym == btop.as.xt.sym;
    case VAL_BOX: return atop.as.box == btop.as.box;
    case VAL_DICT: {
        DictData *da = (DictData*)atop.as.box, *db = (DictData*)btop.as.box;
        if (da->len != db->len) return 0;
        for (int i = 0; i < da->cap; i++) { DictEntry *e = &da->entries[i], *f; if (!e->key) continue;
            if (!(f = dict_get(db, e->key, e->klen)) || !val_equal(e->vals, e->nvals, f->vals, f->nvals)) return 0; }
        return 1; }
    case VAL_RECORD: {
        int len = (int)atop.as.compound.len;
        if (len != (int)btop.as.compound.len) return 0;
        for (int p = aslots - 1, k = 0; k < len; k++) {
            int vs = val_slots(a[p-1]); uint32_t key = a[p-1-vs].as.sym;
            ElemRef r = record_field(b, bslots, len, key);
            if (r.base < 0 || !val_equal(&a[p-vs], vs, &b[r.base], r.slots)) return 0;
            p -= vs + 1; }
        return 1; }
    case VAL_TUPLE:
        if ((atop.flags ^ btop.flags) & (VF_LIST|VF_REC|VF_COND)) return 0;
        if (atop.as.compound.env != btop.as.compound.env && (body_reads_names(a, aslots) || body_reads_names(b, bslots))) return 0;
        /* fall through */
    case VAL_LIST: case VAL_TAGGED:
        /* equal lists can differ in slots: an element may be packed in one and not the other */
        if (atop.as.compound.len != btop.as.compound.len || (atop.tag == VAL_TUPLE && aslots != bslots)) return 0;
        for (int p = aslots - 1, q = bslots - 1; p > 0 && q > 0; ) {
            int as = val_slots(a[p-1]), bs = val_slots(b[q-1]);
            if (!val_equal(&a[p-as], as, &b[q-bs], bs)) return 0;
            p -= as; q -= bs; }
        return 1;
    default: break;
    }
    return 0;
}
static uint32_t S_LET, S_EFFECT, S_OK, S_NO, S_TAG, S_CASE, S_MUST, S_AT, S_EDIT, S_INTO, S_KEY, S_VALUE, S_ON, S_SHOW, S_WILD, S_LONG, S_RANGE, S_IF, S_DUP, S_OVER;
static void syms_init(void) {
    S_LET=sym_intern("let"); S_EFFECT=sym_intern("effect");
    S_OK=sym_intern("ok"); S_NO=sym_intern("no"); S_CASE=sym_intern("case"); S_MUST=sym_intern("must");
    S_TAG=sym_intern("tag");
    S_AT=sym_intern("at"); S_EDIT=sym_intern("edit"); S_INTO=sym_intern("into"); S_KEY=sym_intern("key"); S_VALUE=sym_intern("value"); S_WILD=sym_intern("_");
    S_HOLE=sym_intern("..."); S_ON=sym_intern("on"); S_SHOW=sym_intern("show"); S_LONG=sym_intern("long"); S_RANGE=sym_intern("range"); S_IF=sym_intern("if"); S_DUP=sym_intern("dup"); S_OVER=sym_intern("over");
}
/* ---- TYPE CHECKER ---- */
/* ==== TYPES: inference by unification ====
   A type is a term in one pool: a value, a stack (its top and the rest), a record row, a label or a
   tagged type. A variable is a term that union-find binds to another. A body's type is its stack effect:
   a function from the stack it takes to the stack it leaves, whose untouched rest is a variable, so a
   word works on any stack below what it touches. Levels decide what a word's type generalizes. */
enum { K_VAR, K_INT, K_FLOAT, K_SYM, K_LIST, K_DICT, K_BOX, K_SOCK, K_FN, K_REC, K_TAG,
       K_SVAR, K_SNIL, K_SCONS, K_RVAR, K_RNIL, K_REXT, K_LSYM, K_PRESENT, K_ABSENT, K_LEN };
/* Every symbol has the one type K_SYM, and two of them always unify, but not their cells once a literal has
   read a name (Ty.rigid). A symbol literal's name plus one is
   the `sym` of its stack cell (K_SCONS); `{...}` keys and `on` read it. Record keys are K_LSYM. */
/* A row field is the type of its key's value. A closed row (K_RNIL) has no other key. A record has the
   keys its literal names: `into` replaces the value of a key the record has, and never adds one. A tagged
   type (K_TAG) is a row too: each tag the value may carry, with its payload's type as the field. */
/* A tag's label holds its presence in a: K_PRESENT when a value may carry the tag (`tag`, the outputs of a
   signature or a primitive), or a variable: a case names it, or an input takes it (ty_list's in), and a
   signature's input is rigid while its body is checked (ty_presence_meet). A closed row makes a variable K_ABSENT
   instead of refusing it, so a case does not force its clause tags on the value it takes. */
/* A list type's b is its length, K_LEN, which meets another by keeping the weaker promise and the stronger demand.
   a: every list of this type holds at least this many elements; LEN_ANY while nothing has said. b: a literal index
   reads this far (`3 at` asks 4), or a signature asks it. c: while a body is checked against its signature, what the
   signature lets it ask. P_OPEN: a list from a caller, or through a variable, may still join this type, so each
   use shares the one length; a closed length has met every list it stands for, and a later use of the list takes a copy.
   NOTE: Track a lower bound that unification merges. Alternative: the exact length as a type, as Idris's Vect. Then the two
   branches of an if, or a loop that pushes, could not leave lists of different lengths. The bound's cost: a list read with
   `3 at` cannot then join a shorter one, since both take one type. */
#define LEN_ANY INT_MAX
/* What a value variable must be: protocols a word asks of its inputs. */
/* copy: the value may be copied, dropped, bound or stored. A box is not, nor a tagged value that
   may hold one; the stack carries it from the word that makes it to the word that frees it. */
/* P_NOFN: holds no body (ty_no_body). */
enum { P_COPY = 1, P_NOFN = 2, P_OPEN = 4 };
/* rigid: a signature's variable while a body is checked against it, or a stack cell whose name a {...}
   literal took as a key. sealed: the stack below a body
   that must not reach it (`each`, `edit`); instances keep it. */
typedef struct { uint8_t kind, prot, rigid, sealed; int level, a, b, c, link; uint32_t sym; } Ty;
#define GENERIC 0x3fffffff
static Ty *ty; static int ty_n = 1, ty_cap, ty_level;
/* Walks over a type visit each term once, since types share parts: ty_mark holds the walk that last
   saw a term, ty_to what a copying walk made of it. */
static int *ty_mark, *ty_to, ty_stamp;
/* ty_reaches's own marks: it runs inside a copying walk. */
static int *ty_seen, ty_seen_stamp;
static int ty_new(int kind, int a, int b, int c) {
    if (ty_n >= ty_cap) { int old = ty_cap; ty_cap = ty_cap ? 2*ty_cap : 65536;
        ty = realloc(ty, (size_t)ty_cap * sizeof(Ty)); ty_mark = realloc(ty_mark, (size_t)ty_cap * sizeof(int)); ty_to = realloc(ty_to, (size_t)ty_cap * sizeof(int)); ty_seen = realloc(ty_seen, (size_t)ty_cap * sizeof(int));
        if (!ty || !ty_mark || !ty_to || !ty_seen) die("type checker: out of memory for %d types", ty_cap);
        memset(ty + old, 0, (size_t)(ty_cap - old) * sizeof(Ty)); memset(ty_mark + old, 0, (size_t)(ty_cap - old) * sizeof(int)); memset(ty_seen + old, 0, (size_t)(ty_cap - old) * sizeof(int)); }
    ty[ty_n] = (Ty){(uint8_t)kind, 0, 0, 0, ty_level, a, b, c, 0, 0};
    return ty_n++;
}
static int ty_var(void) { return ty_new(K_VAR, 0, 0, 0); }
static int ty_svar(void) { return ty_new(K_SVAR, 0, 0, 0); }
static int ty_tag_label(uint32_t tag, int presence) { int t = ty_new(K_LSYM, presence, 0, 0); ty[t].sym = tag; return t; }
static int ty_len(int least, int need) { int t = ty_new(K_LEN, least, need, LEN_ANY); if (least == LEN_ANY) ty[t].prot = P_OPEN; return t; }
/* A list type whose lists hold at least `least` elements; LEN_ANY for one a caller gives. */
static int ty_list_of(int el, int least) { int n = ty_len(least, 0); return ty_new(K_LIST, el, n, 0); }
static int ty_str(int least) { int t = ty_list_of(ty_new(K_INT, 0, 0, 0), least); ty[t].sym = 1; return t; }
static int ty_isvar(int k) { return k == K_VAR || k == K_SVAR || k == K_RVAR || k == K_LEN; }
/* A variable links to what it is bound to; a structure links to one it was unified with. */
static int ty_find(int t) {
    for (int hops = 0; ty[t].link; hops++) {
        if (hops == ty_n) die("type checker bug: a type links in a cycle (%d hops)", hops);
        if (ty[ty[t].link].link) ty[t].link = ty[ty[t].link].link;
        t = ty[t].link;
    }
    return t;
}
/* A row field's presence, or 0 for a record's field. */
static int ty_presence(int field) { int p = ty[ty[field].a].a; return p ? ty_find(p) : 0; }
static int ty_absent(int field) { int p = ty_presence(field); return p && ty[p].kind == K_ABSENT; }
/* The next term along a stack (b) or a row (c); a chain longer than the pool is a cycle. */
/* hops starts at -ty_n, the pool's size when the walk begins, so a walk that makes terms stays bounded. */
static int ty_rest(int x, int *hops) {
    if (++*hops > 0) die("type checker bug: a stack or row links in a cycle");
    return ty_find(ty[x].kind == K_SCONS ? ty[x].b : ty[x].c);
}
/* The variable or end a stack or a row finishes in. */
static int ty_tail(int r) {
    r = ty_find(r);
    for (int hops = -ty_n; ty[r].kind == K_SCONS || ty[r].kind == K_REXT; r = ty_rest(r, &hops)) {}
    return r;
}
static int ty_depth(int s) { int n = 0; for (int hops = -ty_n; ty[s = ty_find(s)].kind == K_SCONS; s = ty_rest(s, &hops)) n++; return n; }
static int *ty_work, ty_work_cap;
static void ty_work_push(int *n, int t) {
    if (*n >= ty_work_cap) { ty_work_cap = ty_work_cap ? 2*ty_work_cap : 4096; ty_work = realloc(ty_work, (size_t)ty_work_cap * sizeof(int)); if (!ty_work) die("type checker: out of memory for %d terms to visit", ty_work_cap); }
    ty_work[(*n)++] = t;
}
static void ty_work_parts(int *n, int x) { if (ty[x].a) ty_work_push(n, ty[x].a); if (ty[x].b) ty_work_push(n, ty[x].b); if (ty[x].c) ty_work_push(n, ty[x].c); }

/* ---- printing, for messages ---- */
static int ty_print_names[64], ty_print_count;
/* One printed type's buffer: signature notation spells a record as `dict "k" T insert ... rec`. */
#define TY_SHOW_MAX 1024
/* ty_show's calls for one message: a message about a large shared type stops at a budget. */
static int ty_show_calls;
static void ty_print_var(char *out, size_t cap, int t) {
    int k = 0; while (k < ty_print_count && ty_print_names[k] != t) k++;
    if (k == 64) { snprintf(out, cap, "'_"); return; }
    if (k == ty_print_count) ty_print_names[ty_print_count++] = t;
    if (k < 26) snprintf(out, cap, "'%c", 'a' + k); else snprintf(out, cap, "'%d", k);
}
static void ty_show(char *out, size_t cap, int t, int depth);
/* Append to out. A message may be long, but never longer than its buffer: a cut ends in "...", so a
   type that lost its last word (rec, either, fn) says so. The mark backs up to a UTF-8 lead byte, so it
   never splits a character. Every buffer here holds at least 64 bytes. */
static void ty_put(char *out, size_t cap, size_t *len, const char *fmt, ...) {
    if (*len + 1 < cap) {
        va_list ap; va_start(ap, fmt); int n = vsnprintf(out + *len, cap - *len, fmt, ap); va_end(ap);
        if (n >= 0 && *len + (size_t)n < cap) { *len += (size_t)n; return; }
    }
    size_t p = cap - 4; while (p > 0 && ((unsigned char)out[p] & 0xC0) == 0x80) p--;
    memcpy(out + p, "...", 4); *len = cap - 1;
}
/* A body type always names its rest, since a signature's body type without one runs on its list's rest. */
static void ty_show_stack(char *out, size_t cap, int s, int depth) {
    int items[32], n = 0; s = ty_find(s);
    while (ty[s].kind == K_SCONS && n < 32) { items[n++] = ty[s].a; s = ty_find(ty[s].b); }
    size_t len = 0; out[0] = 0;
    if (ty[s].kind == K_SVAR) { char v[16]; ty_print_var(v, sizeof v, s); ty_put(out, cap, &len, "%s %s", v, ty[s].sealed ? "sealed" : "rest"); }
    else if (ty[s].kind == K_SCONS) ty_put(out, cap, &len, "...");
    for (int k = n - 1; k >= 0; k--) { char e[TY_SHOW_MAX]; ty_show(e, sizeof e, items[k], depth + 1); ty_put(out, cap, &len, "%s%s", len ? " " : "", e); }
}
/* The top n values of a stack, bottom first. */
static void ty_show_top(char *out, size_t cap, int s, int n) {
    int items[32], k = 0; s = ty_find(s); ty_show_calls = 0;
    while (ty[s].kind == K_SCONS && k < n && k < 32) { items[k++] = ty[s].a; s = ty_find(ty[s].b); }
    size_t len = 0; out[0] = 0;
    if (k < n && k < 32) ty_put(out, cap, &len, k ? "only %d value%s:" : "nothing", k, k == 1 ? "" : "s");
    for (int j = k - 1; j >= 0; j--) { char e[TY_SHOW_MAX]; ty_show(e, sizeof e, items[j], 1); ty_put(out, cap, &len, "%s%s", len ? " " : "", e); }
}
/* The tagged types ty_show is inside, outermost first, and the ty_print_var key of the name each binds
   with as once it is met again inside itself; 0 until then. */
static int ty_show_path[16], ty_show_key[16], ty_show_n;
static void ty_show(char *out, size_t cap, int t, int depth) {
    if (depth == 0) ty_show_calls = 0;
    if (depth > 8 || ++ty_show_calls > 2000) { snprintf(out, cap, "..."); return; }
    t = ty_find(t); char a[TY_SHOW_MAX], b[TY_SHOW_MAX]; size_t len = 0;
    switch (ty[t].kind) {
    /* P_NOFN has no signature spelling; the message that needs it says so. */
    case K_VAR: ty_print_var(a, sizeof a, t); ty_put(out, cap, &len, "%s %s", a, ty[t].prot & P_COPY ? "copy" : "var"); return;
    case K_INT: ty_put(out, cap, &len, "int"); return;
    case K_FLOAT: ty_put(out, cap, &len, "float"); return;
    case K_SYM: ty_put(out, cap, &len, "sym"); return;
    case K_LIST: { int e = ty_find(ty[t].a), need = ty[ty_find(ty[t].b)].b;
        if (ty[t].sym && ty[e].kind == K_INT) ty_put(out, cap, &len, "str"); else { ty_show(a, sizeof a, e, depth + 1); ty_put(out, cap, &len, "%s 'list tag", a); }
        if (need) ty_put(out, cap, &len, " %d long", need);
        return; }
    case K_DICT: ty_show(a, sizeof a, ty[t].a, depth + 1); ty_put(out, cap, &len, "%s 'dict tag", a); return;
    case K_BOX: ty_show(a, sizeof a, ty[t].a, depth + 1); ty_put(out, cap, &len, "%s 'box tag", a); return;
    case K_SOCK: ty_put(out, cap, &len, "socket"); return;
    case K_FN: ty_show_stack(a, sizeof a, ty[t].a, depth); ty_show_stack(b, sizeof b, ty[t].b, depth); ty_put(out, cap, &len, "[%s] [%s] fn", a, b); return;
    case K_TAG: {
        /* A recursive type: met again on its own path, it prints as a variable that this visit binds with as.
           Each visit takes a fresh name, since a signature refuses one name bound twice. A fresh name's key
           is negative, so it is never a term's. */
        for (int k = 0; k < ty_show_n; k++) if (ty_show_path[k] == t) {
            if (!ty_show_key[k]) ty_show_key[k] = -1 - ty_print_count;
            ty_print_var(b, sizeof b, ty_show_key[k]); ty_put(out, cap, &len, "%s var", b); return; }
        int k = ty_show_n++; ty_show_path[k] = t; ty_show_key[k] = 0;
        ty_show(a, sizeof a, ty[t].a, depth + 1); ty_show_n--;
        if (ty_show_key[k]) { ty_print_var(b, sizeof b, ty_show_key[k]); ty_put(out, cap, &len, "%s either %s as", a, b); }
        else ty_put(out, cap, &len, "%s either", a);
        return; }
    /* A row is a dict of types; the key "_" holds an open rest. */
    case K_REC: case K_REXT: case K_RNIL: case K_RVAR: {
        int r = ty[t].kind == K_REC ? ty_find(ty[t].a) : t; ty_put(out, cap, &len, "dict");
        for (int hops = -ty_n; ty[r].kind == K_REXT; r = ty_rest(r, &hops)) {
            if (!ty_absent(r)) {
                ty_show(a, sizeof a, ty[r].b, depth + 1); ty_put(out, cap, &len, " \"");
                for (const char *c = sym_name(ty[ty[r].a].sym); *c; c++) ty_put(out, cap, &len, *c == '"' || *c == '\\' ? "\\%c" : "%c", *c);
                ty_put(out, cap, &len, "\" %s insert", a); }
        }
        if (ty[r].kind == K_RVAR) { ty_print_var(a, sizeof a, r); ty_put(out, cap, &len, " \"_\" %s %s insert", a, ty[r].prot & P_COPY ? "copy" : "var"); }
        if (ty[t].kind == K_REC) ty_put(out, cap, &len, " rec");
        return;
    }
    case K_SVAR: case K_SNIL: case K_SCONS: ty_show_stack(out, cap, t, depth); return;
    default: die("type checker bug: ty_show met a term of kind %d", ty[t].kind);
    }
}

/* ---- unification ----
   ty_why says what failed, for the caller's message. The occurs check walks the term being bound and
   lowers the levels of its variables to v's. A type may contain itself only through a tag payload that
   holds no body, so a path to v that crosses a tagged type and no body type is no occurrence: 1 is an
   occurrence, 3 one through a tag payload that holds a body, 2 a rigid variable from outside. */
static char ty_why[2*TY_SHOW_MAX];
/* The word whose body is being checked against its signature, plus one; 0 for none. A presence its body
   makes present records it, so a caller's refusal can say why. */
static uint32_t ty_defining;
enum { OCC_TAG = 1, OCC_FN = 2 };
/* ty_need's variable stands for no other list, so binding it opens no length. */
static int ty_asking;
static int ty_occurs(int v, int t, int level) {
    /* A work item is a term and the OCC_ kinds its path crossed. A rank says what a walk on from a term
       can still find. Rank 1, a path through a tag only: an occurrence through a body. Rank 2, a path
       through nothing: that and any occurrence that crosses no tag. Rank 3, a path through a body: any
       occurrence. A term is walked again only at a higher rank. This walk's marks are stamp + rank, so
       ty_stamp moves by 3 and no other walk's stamp meets them. */
    static const int rank[4] = {2, 1, 3, 3};
    int n = 0, stamp = ty_stamp; ty_stamp += 3; ty_work_push(&n, t << 2);
    while (n) {
        int w = ty_work[--n], path = w & 3, x = ty_find(w >> 2);
        /* The last part pushed is the next popped, so the walk goes on with it in place: the order stays a stack's. */
        for (;;) {
            if (x == v) { if (path == OCC_TAG) break; return path & OCC_TAG ? 3 : 1; }
            if (ty_mark[x] > stamp && ty_mark[x] - stamp >= rank[path]) break;
            ty_mark[x] = stamp + rank[path];
            if (ty[x].kind == K_LEN && !ty_asking) ty[x].prot |= P_OPEN;
            if (ty_isvar(ty[x].kind)) { if (ty[x].level > level && ty[x].level != GENERIC) { if (ty[x].rigid) return 2; ty[x].level = level; } break; }
            path |= ty[x].kind == K_TAG ? OCC_TAG : ty[x].kind == K_FN ? OCC_FN : 0;
            int a = ty[x].a;
            /* A row field's label holds only a tag's presence: a constant has no parts, so only a variable is walked. */
            if (ty[x].kind == K_REXT) { int p = ty_presence(x);
                /* a signature input's tag that a value from outside the body would carry: present, as in ty_presence_meet */
                if (p && ty_isvar(ty[p].kind) && ty[p].rigid && ty[p].level > level && ty[p].level != GENERIC) { int pr = ty_new(K_PRESENT, 0, 0, 0); ty[pr].sym = ty_defining; ty[p].link = pr; p = 0; }
                a = p && ty_isvar(ty[p].kind) ? p : 0; }
            int parts[3] = {a, ty[x].b, ty[x].c}, k = 3;
            while (k && !parts[k - 1]) k--;
            if (!k) break;
            for (int j = 0; j < k - 1; j++) if (parts[j]) ty_work_push(&n, parts[j] << 2 | path);
            x = ty_find(parts[k - 1]);
        }
    }
    return 0;
}
static int ty_unify_at(int a, int b, int depth);
static int ty_copy_parts(int t);
static int ty_no_body(int t);
static int ty_fixed(int v) { return ty[v].rigid || ty[v].sealed; }
/* A compound kind by name, for a message where the full type would read as another type (`int list`
   prints as str). */
static const char *ty_kind_noun(int k) {
    switch (k) { case K_LIST: return "a list"; case K_DICT: return "a dict"; case K_BOX: return "a box"; case K_REC: return "a record";
    case K_FN: return "a body"; case K_TAG: return "a tagged value"; default: return 0; }
}
static int ty_rigid_rest;
/* The last failed unify met two stacks of different depths. */
static int ty_depth_why;
/* The rows being unified are a tagged type's, not a record's: messages name tags. ty_why_tag: ty_why
   already names the tag whose payloads clash. */
static int ty_row_tag, ty_why_tag;
static int ty_bind(int v, int t) {
    /* Two sealed rests meet: a signature's (rigid) one stands for the caller's, so the free one links to it. Two rigid ones clash. */
    if (ty[v].sealed && ty[t].kind == K_SVAR && ty[t].sealed && !(ty[v].rigid && ty[t].rigid)) { if (ty[v].rigid) ty[t].link = v; else ty[v].link = t; return 0; }
    if (ty_fixed(v) && !(ty_isvar(ty[t].kind) && !ty_fixed(t))) {
        if (ty[v].sealed || (ty_isvar(ty[t].kind) && ty[t].sealed)) { snprintf(ty_why, sizeof ty_why, "this body must turn its inputs into one value and cannot reach the stack below them"); return 1; }
        if (ty[v].kind == K_SVAR && (ty[t].kind == K_SCONS || ty[t].kind == K_SNIL)) { snprintf(ty_why, sizeof ty_why, "the body takes or leaves a different number of values than the signature declares"); ty_rigid_rest = 1; return 1; }
        if (ty[v].kind == K_RVAR && (ty[t].kind == K_REXT || ty[t].kind == K_RNIL)) { char s[TY_SHOW_MAX]; ty_show(s, sizeof s, t, 0);
            snprintf(ty_why, sizeof ty_why, "the signature's open %s ends in %s the caller chooses, but here the body needs them to be %s", ty_row_tag ? "tag set" : "record", ty_row_tag ? "tags" : "keys", ty[t].kind == K_RNIL ? "none" : s); return 1; }
        char s[TY_SHOW_MAX]; ty_show(s, sizeof s, t, 0); snprintf(ty_why, sizeof ty_why, "a type the signature leaves open is %s here", s); return 1; }
    if (ty_fixed(v)) { int x = v; v = t; t = x; }
    int occ = ty_occurs(v, t, ty[v].level);
    if (occ == 2) { snprintf(ty_why, sizeof ty_why, "a type the signature leaves open would have to be a type from outside the body"); return 1; }
    if (occ) {
        int n = ty_depth(t), x = ty_tail(t);
        /* The stack does not end in v, so v is inside a value on it: a body's type that names this stack. */
        if (ty[v].kind == K_SVAR && n && x != v) snprintf(ty_why, sizeof ty_why, "a copy of the body lies below it on the stack. dup, or a second lookup of a body bound with let, gives both copies one type, so one copy cannot run while the other lies below it");
        else if (ty[v].kind == K_SVAR && n) ty_depth_why = 1, snprintf(ty_why, sizeof ty_why, "one path leaves %d more value%s on the stack than the other, so a branch, clause, loop pass or recursive call changes the stack's depth", n, n == 1 ? "" : "s");
        else if (occ == 3) { char s[TY_SHOW_MAX], w[64]; ty_show(w, sizeof w, v, 0); ty_show(s, sizeof s, t, 0);
            snprintf(ty_why, sizeof ty_why, "%s would have to be %s, which holds it inside a body. A type contains itself only through a tag payload that holds no body", w, s); }
        else if (ty[v].kind == K_RVAR) snprintf(ty_why, sizeof ty_why, ty_row_tag ? "a tagged type would have to contain itself: one path adds a tag the other has not" : "a record would have to contain itself: one path adds a field the other has not");
        else { char s[TY_SHOW_MAX]; ty_show(s, sizeof s, t, 0); snprintf(ty_why, sizeof ty_why, "a value would have to contain itself, as %s", s); }
        return 1; }
    if ((ty[v].kind == K_VAR || ty[v].kind == K_RVAR) && ty[v].prot) {
        if (ty[t].kind == ty[v].kind && ty_fixed(t) && (ty[v].prot & ~ty[t].prot)) {
            snprintf(ty_why, sizeof ty_why, ty[v].prot & ~ty[t].prot & P_COPY ? "the body needs a copyable value where the signature allows any type"
                : "a value bound with let after a body was made in its scope cannot hold a body, but the signature allows one here"); return 1; }
        if (ty[t].kind == ty[v].kind) ty[t].prot |= ty[v].prot;
        else {
            int need = ty[v].prot;
            /* before the link, so a message shows the variable that refused t */
            if ((need & P_NOFN) && ty_no_body(t)) return 1;
            need &= ~P_NOFN;
            ty[v].link = t;
            if ((need & P_COPY) && (ty[t].kind == K_TAG || ty[t].kind == K_REXT || ty[t].kind == K_RNIL)) {
                if (ty_copy_parts(t)) return 1;
                need &= ~P_COPY; }
            int k = ty[t].kind;
            if ((need & P_COPY) && !(k == K_INT || k == K_FLOAT || k == K_SYM || k == K_FN || k == K_LIST || k == K_DICT || k == K_REC)) {
                char s[TY_SHOW_MAX]; ty_show(s, sizeof s, t, 0);
                if (ty[t].kind == K_BOX) snprintf(ty_why, sizeof ty_why, "%s is a box: it cannot be copied, dropped, bound or stored. Free it, or pass it to a word that takes it", s);
                else snprintf(ty_why, sizeof ty_why, "%s is not copyable", s);
                return 1; }
            return 0;
        }
    }
    ty[v].link = t; return 0;
}
/* t must be copyable: unify it with a variable that asks so. */
static int ty_need(int t) { int w = ty_var(), was = ty_asking; ty[w].prot = P_COPY; ty_asking = 1; int bad = ty_unify_at(t, w, 0); ty_asking = was; return bad; }
/* A tagged type, or a tag row, is copyable when every payload it may hold is; an open row asks it of the
   tags it gains later. The term's own prot marks it checked, so a recursive type ends. */
static int ty_copy_parts(int t) {
    c_stack_check("while checking what a value holds");
    t = ty_find(t);
    if (ty[t].prot & P_COPY) return 0;
    ty[t].prot |= P_COPY;
    int r = ty[t].kind == K_TAG ? ty_find(ty[t].a) : t;
    for (int hops = -ty_n; ty[r].kind == K_REXT; r = ty_rest(r, &hops))
        if (!ty_absent(r) && ty_need(ty[r].b)) return 1;
    if (ty[r].kind == K_RVAR) {
        if (ty_fixed(r) && !(ty[r].prot & P_COPY)) { snprintf(ty_why, sizeof ty_why, "the body needs a copyable value where the signature allows any tagged value"); return 1; }
        ty[r].prot |= P_COPY; }
    return 0;
}
/* t holds no body. A let binds such a value after its scope made a body (ty_taint): a body made in a
   scope keeps that scope's names alive, so a binding there that holds one could keep itself alive and
   never be freed. Variables and open rows take P_NOFN, so a later binding cannot add a body either. A
   term's own P_NOFN marks it checked, so a recursive type ends. */
static int ty_no_body(int t) {
    c_stack_check("while checking what a value holds");
    t = ty_find(t);
    if (ty[t].prot & P_NOFN) return 0;
    switch (ty[t].kind) {
    case K_FN: snprintf(ty_why, sizeof ty_why, "a value bound with let after a body was made in its scope cannot hold a body, since the binding could keep its own scope alive"); return 1;
    case K_VAR: case K_RVAR:
        if (ty_fixed(t)) { snprintf(ty_why, sizeof ty_why, "a value bound with let after a body was made in its scope cannot hold a body, but the signature allows one here"); return 1; }
        ty[t].prot |= P_NOFN; return 0;
    case K_LIST: case K_DICT: case K_BOX: case K_REC: case K_TAG: ty[t].prot |= P_NOFN; return ty_no_body(ty[t].a);
    case K_REXT: ty[t].prot |= P_NOFN; return (!ty_absent(t) && ty_no_body(ty[t].b)) || ty_no_body(ty[t].c);
    default: return 0;
    }
}
static int ty_row_take(int r, uint32_t label, int *field, int *rest, int *presence, int depth);
/* Recursion follows nesting; a stack or a row is a chain, which the loop walks. A structure found equal
   to another links to it only once the whole chain is unified: an occurs check during the chain must
   still see the parts of both. */
static struct { int a, b; } *ty_links; static int ty_links_n, ty_links_cap;
/* The tagged types being unified, outermost first: a recursive type meets a pair again inside it, and
   that pair is unified once the outer one is. */
static struct { int a, b; } *ty_tag_pairs; static int ty_tag_pairs_n, ty_tag_pairs_cap;
static int ty_unify_chain(int a, int b, int depth);
static int ty_unify_at(int a, int b, int depth) {
    int base = ty_links_n, r = ty_unify_chain(a, b, depth);
    /* an inner unify links its structures when it returns, so a pair may already be one */
    if (!r) for (int k = base; k < ty_links_n; k++) { int x = ty_find(ty_links[k].a), y = ty_find(ty_links[k].b); if (x != y) ty[x].link = y; }
    ty_links_n = base; return r;
}
static void ty_present_hint(int p, uint32_t tag) {
    if (!p) return;
    p = ty_find(p);
    if (ty[p].kind != K_PRESENT || !ty[p].sym) return;
    size_t n = strlen(ty_why);
    snprintf(ty_why + n, sizeof ty_why - n, ". '%s' takes '%s present, because its body uses this input where '%s may be present", sym_name(ty[p].sym - 1), sym_name(tag), sym_name(tag));
}
/* Two presences of one tag meet. A rigid one is a signature input's: its caller decides it, so the body
   may never make it absent. Meeting present, another rigid one, or a variable from outside the body,
   which it cannot bind, it becomes present: the body must treat the tag as present, and the signature
   then takes it present. */
static int ty_presence_meet(int pa, int pb, uint32_t tag, int depth) {
    pa = ty_find(pa); pb = ty_find(pb);
    if (pa == pb) return 0;
    int ra = ty_isvar(ty[pa].kind) && ty[pa].rigid, rb = ty_isvar(ty[pb].kind) && ty[pb].rigid;
    if (rb && !ra) { int x = pa; pa = pb; pb = x; ra = 1; rb = 0; }
    if (ra) {
        if (ty[pb].kind == K_ABSENT) { snprintf(ty_why, sizeof ty_why, "one side may be tagged '%s, as a signature declares for what it takes, and the other never is", sym_name(tag)); return 1; }
        if (rb || ty[pb].kind == K_PRESENT || ty[pb].level < ty[pa].level) {
            int pr = ty_new(K_PRESENT, 0, 0, 0); ty[pr].sym = ty_defining; ty[pa].link = pr;
            if (ty_isvar(ty[pb].kind)) ty[pb].link = pr;
            return 0; }
        ty[pb].link = pa; return 0; }
    if (ty_isvar(ty[pa].kind) || ty_isvar(ty[pb].kind)) return ty_unify_at(pa, pb, depth + 1);
    if (ty[pa].kind != ty[pb].kind) { snprintf(ty_why, sizeof ty_why, ty[pa].kind == K_PRESENT ? "this value is never tagged '%s" : "it may be tagged '%s, which is not one of the tags this takes", sym_name(tag)); ty_present_hint(pa, tag); ty_present_hint(pb, tag); return 1; }
    return 0;
}
/* Two lists meet: the type they now share promises the shorter length and carries the longer demand. */
static int ty_len_meet(int a, int b) {
    int least = ty[a].a < ty[b].a ? ty[a].a : ty[b].a, need = ty[a].b > ty[b].b ? ty[a].b : ty[b].b, cap = ty[a].c < ty[b].c ? ty[a].c : ty[b].c, have = least < cap ? least : cap;
    if (need > have) {
        const char *s = need == 1 ? "" : "s";
        if (have) snprintf(ty_why, sizeof ty_why, "a list here must hold at least %d element%s, but it may hold only %d", need, s, have);
        else snprintf(ty_why, sizeof ty_why, "a list here must hold at least %d element%s, but it may be empty. Check its length first, as in `xs %d long must`", need, s, need);
        return 1; }
    ty[a].link = b; ty[b].a = least; ty[b].b = need; ty[b].c = cap; ty[b].prot |= ty[a].prot; if (ty[a].level < ty[b].level) ty[b].level = ty[a].level;
    return 0;
}
static int ty_unify_chain(int a, int b, int depth) {
  int row_tail = 0; /* the tail of the row this call walks: the same for every entry of it */
  for (;;) {
    if ((depth & 255) == 255) c_stack_check("while unifying types");
    a = ty_find(a); b = ty_find(b);
    if (a == b) return 0;
    if (ty[a].kind == K_LEN) return ty_len_meet(a, b);
    if (ty_isvar(ty[a].kind)) return ty_bind(a, b);
    if (ty_isvar(ty[b].kind)) return ty_bind(b, a);
    /* a closed tag set meets what is left of a set with more tags: a tag a case named is absent */
    if (ty_row_tag && ty[a].kind == K_RNIL && ty[b].kind == K_REXT) {
        int p = ty_presence(b);
        if (!p || ty[p].kind == K_PRESENT) { snprintf(ty_why, sizeof ty_why, "it may be tagged '%s, which is not one of the tags this takes", sym_name(ty[ty[b].a].sym)); ty_present_hint(p, ty[ty[b].a].sym); return 1; }
        if (ty_presence_meet(p, ty_new(K_ABSENT, 0, 0, 0), ty[ty[b].a].sym, depth)) return 1;
        b = ty[b].c; continue; }
    if (ty[a].kind == K_RNIL && ty[b].kind == K_REXT) { int x = a; a = b; b = x; }
    if (ty[a].kind != ty[b].kind && !(ty[a].kind == K_REXT && ty[b].kind == K_RNIL)) {
        char s1[TY_SHOW_MAX], s2[TY_SHOW_MAX];
        if (ty[a].kind == K_SNIL || ty[b].kind == K_SNIL) ty_depth_why = 1, snprintf(ty_why, sizeof ty_why, "the stack is shorter than this needs");
        else {
            ty_show(s2, sizeof s2, b, 0);
            if (!ty_kind_noun(ty[a].kind)) ty_show(s1, sizeof s1, a, 0);
            snprintf(ty_why, sizeof ty_why, "%s is not %s%s", s2, ty_kind_noun(ty[a].kind) ? ty_kind_noun(ty[a].kind) : s1,
                      ty[a].kind == K_LIST && ty[b].kind == K_DICT ? ". Iterate a dict with dict-entries: it leaves the dict and a list of {'key k 'value v}" : "");
        }
        return 1;
    }
    switch (ty[a].kind) {
    case K_REXT: {
        /* Take a's first entry out of b, then meet the rests. If taking it binds a's own tail, the two
           rows differ only in order around one shared tail, and no finite row satisfies both. */
        /* a nested unify of a recursive type may bind the tail first */
        if (!row_tail || ty_find(row_tail) != row_tail) row_tail = ty_tail(a);
        int f, rest, pb, tail = row_tail, pa = ty_presence(a), took = ty_row_take(b, ty[ty[a].a].sym, &f, &rest, &pb, 0);
        if (took == 1 || (took == 2 && (!pa || ty[pa].kind == K_PRESENT))) { if (took == 2) ty_present_hint(pa, ty[ty[a].a].sym); return 1; }
        /* b is closed without a's tag, which a case named: absent */
        if (took == 2) { if (ty_presence_meet(pa, ty_new(K_ABSENT, 0, 0, 0), ty[ty[a].a].sym, depth)) return 1; a = ty[a].c; continue; }
        if (ty_isvar(ty[tail].kind) && ty_find(tail) != tail) { snprintf(ty_why, sizeof ty_why, "these two rows would have to contain each other"); return 1; }
        if (pa && pb && ty_presence_meet(pa, pb, ty[ty[a].a].sym, depth)) return 1;
        /* no value carries an absent tag, so its payload has no type to agree on */
        if (pa && ty[ty_find(pa)].kind == K_ABSENT) { a = ty[a].c; b = rest; continue; }
        if (ty_unify_at(ty[a].b, f, depth + 1)) {
            /* the innermost tag names the clash */
            if (ty_row_tag && !ty_why_tag) { char w[sizeof ty_why]; snprintf(w, sizeof w, "'%s has two payload types: %s", sym_name(ty[ty[a].a].sym), ty_why); snprintf(ty_why, sizeof ty_why, "%s", w); ty_why_tag = 1; }
            return 1; }
        a = ty[a].c; b = rest; continue;
    }
    default: {
        /* a stack cell keeps a literal's name only while every cell it meets has the same one */
        if (ty[a].kind == K_SCONS) {
            int key = ty[a].rigid ? a : b, taken = ty[key].rigid;
            if (ty[a].sym != ty[b].sym) {
                if (taken) { const char *k = sym_name(ty[key].sym - 1); uint32_t other = ty[key == a ? b : a].sym;
                    snprintf(ty_why, sizeof ty_why, "a {...} literal took '%s as its key, and %s%s may come in its place here. Write the key in the literal, as in {'%s 1}", k, other ? "'" : "another symbol", other ? sym_name(other - 1) : "", k); return 1; }
                ty[a].sym = ty[b].sym = 0; }
            ty[a].rigid = ty[b].rigid = (uint8_t)taken; }
        /* once equal, a stands for b: a pair two types share is unified once */
        int na = ty[a].b, nb = ty[b].b, tag = ty_row_tag, pairs = ty_tag_pairs_n;
        if (ty[a].kind == K_TAG) {
            for (int k = 0; k < ty_tag_pairs_n; k++) {
                int x = ty_find(ty_tag_pairs[k].a), y = ty_find(ty_tag_pairs[k].b);
                if ((x == a && y == b) || (x == b && y == a)) return 0; }
            if (ty_tag_pairs_n == ty_tag_pairs_cap) { ty_tag_pairs_cap = ty_tag_pairs_cap ? 2*ty_tag_pairs_cap : 64; ty_tag_pairs = realloc(ty_tag_pairs, (size_t)ty_tag_pairs_cap * sizeof *ty_tag_pairs);
                if (!ty_tag_pairs) die("type checker: out of memory for %d tagged types being unified", ty_tag_pairs_cap); }
            ty_tag_pairs[ty_tag_pairs_n].a = a; ty_tag_pairs[ty_tag_pairs_n++].b = b; }
        if (ty[a].kind == K_TAG || ty[a].kind == K_REC) ty_row_tag = ty[a].kind == K_TAG;
        int bad = ty[a].a && ty_unify_at(ty[a].a, ty[b].a, depth + 1);
        ty_tag_pairs_n = pairs; ty_row_tag = tag;
        if (bad) return 1;
        if (ty[a].c && ty_unify_at(ty[a].c, ty[b].c, depth + 1)) return 1;
        /* A str and an int list are one type; linking them would make one print as the other. */
        if (ty[a].kind == K_LIST && ty[a].sym != ty[b].sym) { if (!na) return 0; a = na; b = nb; continue; }
        if (ty_links_n == ty_links_cap) { ty_links_cap = ty_links_cap ? 2*ty_links_cap : 1024; ty_links = realloc(ty_links, (size_t)ty_links_cap * sizeof *ty_links);
            if (!ty_links) die("type checker: out of memory for %d unified structures", ty_links_cap); }
        ty_links[ty_links_n].a = a; ty_links[ty_links_n++].b = b;
        if (!na) return 0;
        a = na; b = nb; continue;
    }
    }
  }
}
static int ty_unify(int a, int b) { ty_why[0] = 0; ty_depth_why = 0; ty_why_tag = 0; return ty_unify_at(a, b, 0); }
/* Row r without its most recent field `label`: that field's type, its presence and the rest. An open row
   gains it. 2: r is closed without it. */
static int ty_row_take(int r, uint32_t label, int *field, int *rest, int *presence, int depth) {
    if (depth > 4096) die("type checker: a record has more than %d fields", depth);
    r = ty_find(r);
    if (ty[r].kind == K_REXT) {
        if (ty[ty[r].a].sym == label) { *field = ty[r].b; *rest = ty[r].c; *presence = ty_presence(r); return 0; }
        int f, rr, p, took = ty_row_take(ty[r].c, label, &f, &rr, &p, depth + 1); if (took) return took;
        *field = f; *presence = p; *rest = ty_new(K_REXT, ty[r].a, ty[r].b, rr); return 0;
    }
    if (ty[r].kind == K_RVAR) {
        int f = ty_var(), rr = ty_new(K_RVAR, 0, 0, 0), p = ty_row_tag ? ty_var() : 0, l = ty_tag_label(label, p);
        ty[f].level = ty[rr].level = ty[r].level; if (p) ty[p].level = ty[r].level;
        if (ty_bind(r, ty_new(K_REXT, l, f, rr))) return 1;
        *field = f; *rest = rr; *presence = p; return 0;
    }
    if (ty[r].kind == K_RNIL) { if (ty_row_tag) snprintf(ty_why, sizeof ty_why, "this value is never tagged '%s", sym_name(label));
        else snprintf(ty_why, sizeof ty_why, "one record has '%s and the other has not", sym_name(label)); return 2; }
    snprintf(ty_why, sizeof ty_why, "this is not a record row"); return 1;
}

/* ---- generalizing and instantiating ----
   A word's type generalizes the variables made at a deeper level than its definition; each use of the
   word copies them fresh. */
static void ty_generalize(int t) {
    int n = 0, stamp = ++ty_stamp; ty_work_push(&n, t);
    while (n) {
        int x = ty_find(ty_work[--n]);
        if (ty_mark[x] == stamp) continue;
        ty_mark[x] = stamp;
        if (ty_isvar(ty[x].kind)) { if (ty[x].level > ty_level) ty[x].level = GENERIC; continue; }
        ty_work_parts(&n, x);
    }
}
/* t reaches v, or for v 0 a generic variable. A copy of a recursive type that reaches neither would
   differ from it only by the copy itself, and a variable bound to that copy would unroll the type. */
static int ty_reaches(int t, int v) {
    int n = 0, stamp = ++ty_seen_stamp; ty_work_push(&n, t);
    while (n) {
        int x = ty_find(ty_work[--n]);
        if (ty_seen[x] == stamp) continue;
        ty_seen[x] = stamp;
        if (v ? x == v : ty_isvar(ty[x].kind) && ty[x].level == GENERIC) return 1;
        if (!ty_isvar(ty[x].kind)) ty_work_parts(&n, x);
    }
    return 0;
}
/* The variables the last instantiation made, for ty_rigid. */
static int *ty_memo_to, ty_memo_n, ty_memo_cap;
/* t with variable v replaced by w, or for v 0 each generic variable by a fresh one; parts without them are shared. */
static int ty_copy(int t, int v, int w, int stamp, int depth) {
    if ((depth & 255) == 255) c_stack_check("while copying a type");
    t = ty_find(t);
    if (t == v) return w;
    if (ty_mark[t] == stamp) return ty_to[t];
    int r = t;
    if (ty_isvar(ty[t].kind)) {
        if (!v && ty[t].level == GENERIC) {
            r = ty_new(ty[t].kind, 0, 0, 0); ty[r].prot = ty[t].prot; ty[r].sealed = ty[t].sealed;
            /* a closed length's demands were met where they were made */
            if (ty[t].kind == K_LEN) { ty[r].a = ty[t].a; ty[r].b = ty[t].prot & P_OPEN ? ty[t].b : 0; ty[r].c = LEN_ANY; }
            if (ty_memo_n == ty_memo_cap) { ty_memo_cap = ty_memo_cap ? 2*ty_memo_cap : 256; ty_memo_to = realloc(ty_memo_to, (size_t)ty_memo_cap * sizeof(int));
                if (!ty_memo_to) die("type checker: out of memory for %d type variables", ty_memo_cap); }
            ty_memo_to[ty_memo_n++] = r;
        }
    } else if (ty[t].kind == K_TAG) {
        /* A recursive type meets t again inside it: the copy is recorded first, so the cycle copies once. */
        if (ty_reaches(t, v)) { r = ty_new(K_TAG, 0, 0, 0); ty_mark[t] = stamp; ty_to[t] = r; int a = ty_copy(ty[t].a, v, w, stamp, depth + 1); ty[r].a = a; }
    } else if (ty[t].a || ty[t].b || ty[t].c) {
        int a = ty[t].a ? ty_copy(ty[t].a, v, w, stamp, depth + 1) : 0, b = ty[t].b ? ty_copy(ty[t].b, v, w, stamp, depth + 1) : 0, c = ty[t].c ? ty_copy(ty[t].c, v, w, stamp, depth + 1) : 0;
        if (a != ty[t].a || b != ty[t].b || c != ty[t].c) { r = ty_new(ty[t].kind, a, b, c); ty[r].sym = ty[t].sym; ty[r].rigid = ty[t].rigid; }
    }
    ty_mark[t] = stamp; ty_to[t] = r; return r;
}
/* The type of one use of a value bound to a name: a list whose length is closed takes a length of its own, so what one
   use asks or joins leaves the others alone. */
static int ty_use(int t) {
    t = ty_find(t); int n = ty[t].kind == K_LIST ? ty_find(ty[t].b) : 0;
    if (!n || ty[n].prot & P_OPEN) return t;
    int c = ty_list_of(ty[t].a, ty[n].a); ty[c].sym = ty[t].sym; return c;
}
static int ty_instantiate(int t) { ty_memo_n = 0; return ty_copy(t, 0, 0, ++ty_stamp, 0); }

/* The type of every primitive: 'name [ins] [outs], bottom first, in a signature's notation. A body's
   stack rest is 's rest; where a body runs on the stack below a word's inputs, the two rests are the same
   name. 'r sealed is a rest the body may not reach: the runtime keeps other values there. 'n long names a list's
   length: what comes out is at least as long as what went in. `at`, `into`, `edit` and `long` take their key or count
   from the program's text, so ty_range types them. */
static const char *TYPES =
    "'dup ['a var] ['a var 'a var] 'drop ['a var] [] 'swap ['a var 'b var] ['b var 'a var] 'over ['a var 'b var] ['a var 'b var 'a var]\n"
    "'plus [int int] [int] 'sub [int int] [int] 'mul [int int] [int] 'div [int int] [int]\n"
    "'fplus [float float] [float] 'fsub [float float] [float] 'fmul [float float] [float] 'fdiv [float float] [float]\n"
    "'mod [int int] [int] 'band [int int] [int] 'bor [int int] [int] 'bxor [int int] [int]\n"
    "'shl [int int] [int] 'shr [int int] [int]\n"
    "'eq ['a var 'a var] [int] 'lt [int int] [int] 'flt [float float] [int]\n"
    "'itof [int] [float] 'ftoi [float] [int] 'float-str [float] [str] 'float-bits [float] [int] 'bits-float [int] [float] 'fsqrt [float] [float] 'ffloor [float] [float] 'fround [float] [float]\n"
    "'fexp [float] [float] 'flog [float] [float] 'fpow [float float] [float] 'fatan2 [float float] [float]\n"
    "'print ['a var] [] 'millis [] [int] 'datetime [] [int 'list tag 9 long] 'calendar [int int int] [int 'list tag 9 long] 'random [int] [int] 'isheadless [] [int]\n"
    "'apply ['s rest ['s rest] ['t rest] fn] ['t rest] 'dip ['s rest 'x var ['s rest] ['t rest] fn] ['t rest 'x var]\n"
    "'if ['s rest int ['s rest] ['t rest] fn ['s rest] ['t rest] fn] ['t rest] 'while ['a rest ['a rest] ['b rest int] fn ['b rest] ['a rest] fn] ['b rest]\n"
    "'each ['s rest 'a var 'list tag 'n long ['r sealed 'a var] ['r sealed 'b var] fn] ['s rest 'b var 'list tag 'n long] 'fold ['s rest 'a var 'list tag 'b var ['r sealed 'b var 'a var] ['r sealed 'b var] fn] ['s rest 'b var]\n"
    "'filter ['s rest 'a var 'list tag ['r sealed 'a var] ['r sealed int] fn] ['s rest 'a var 'list tag]\n"
    "'len ['a var 'list tag] [int] 'push ['a var 'list tag 'n long 'a var] ['a var 'list tag 'n long] 'pop ['a var 'list tag] ['a var 'list tag dict \"ok\" 'a var insert \"no\" [] [] fn insert either]\n"
    "'get ['a var 'list tag int] [dict \"ok\" 'a var insert \"no\" [] [] fn insert either] 'peek ['a var 'list tag 'n long int] ['a var 'list tag 'n long dict \"ok\" 'a var insert \"no\" [] [] fn insert either]\n"
    "'put ['a var 'list tag 'n long 'a var int] [dict \"ok\" 'a var 'list tag 'n long insert \"no\" [] [] fn insert either] 'cat ['a var 'list tag 'n long 'a var 'list tag] ['a var 'list tag 'n long] 'reverse ['a var 'list tag 'n long] ['a var 'list tag 'n long]\n"
    "'take-n ['a var 'list tag int] ['a var 'list tag] 'drop-n ['a var 'list tag int] ['a var 'list tag] 'range [int int] [int 'list tag] 'sort [int 'list tag 'n long] [int 'list tag 'n long]\n"
    "'index-of ['a var 'list tag 'a var] [dict \"ok\" int insert \"no\" [] [] fn insert either] 'zip ['a var 'list tag 'a var 'list tag] ['a var 'list tag 2 long 'list tag]\n"
    "'utf8-check [str] [dict \"ok\" int insert \"no\" int insert either]\n"
    "'str-find [str str] [dict \"ok\" int insert \"no\" [] [] fn insert either] 'str-split [str str] [str 'list tag 1 long]\n"
    "'must [dict \"ok\" 'a var insert \"no\" 'b var insert either] ['a var] 'fail ['a rest str] ['b rest]\n"
    "'pthen ['s rest dict \"ok\" 'a var insert \"no\" 'b var insert either 'd copy ['s rest 'a var] ['s rest 'd copy dict \"ok\" 'c var insert \"no\" 'b var insert either] fn] ['s rest 'd copy dict \"ok\" 'c var insert \"no\" 'b var insert either]\n"
    "'box ['a var] ['a var 'box tag] 'free ['a var 'box tag] [] 'mutate ['s rest 'a var 'box tag ['r sealed 'a var] ['r sealed 'b var] fn] ['s rest 'b var 'box tag] 'lend ['s rest 'a var 'box tag ['r sealed 'a var] ['r sealed 'b var] fn] ['s rest 'a var 'box tag 'b var]\n"
    "'dict [] ['a var 'dict tag] 'insert ['a var 'dict tag str 'a var] ['a var 'dict tag] 'of ['a var 'dict tag str] ['a var 'dict tag dict \"ok\" 'a var insert \"no\" str insert either]\n"
    "'remove ['a var 'dict tag str] ['a var 'dict tag] 'dict-entries ['a var 'dict tag] ['a var 'dict tag dict \"key\" str insert \"value\" 'a var insert rec 'list tag]\n"
    "'read [str] [dict \"ok\" str insert \"no\" str insert either] 'write [str str] [dict \"ok\" int insert \"no\" str insert either] 'ls [str] [dict \"ok\" str 'list tag insert \"no\" str insert either]\n"
    "'args [] [str 'list tag]\n"
    "'render-midi [dict \"division\" int insert \"events\" str insert rec dict \"channel\" int insert \"font\" str insert rec 'list tag] [dict \"ok\" dict \"rate\" int insert \"pcm\" str insert rec insert \"no\" str insert either]\n"
    /* a socket is its own type: the runtime keeps it as a plain int fd, but free, lend and mutate must not reach it */
    "'tcp-connect [str int] [dict \"ok\" socket insert \"no\" str insert either] 'tcp-send [socket str] [socket dict \"ok\" int insert \"no\" str insert either]\n"
    "'tcp-recv [socket int] [socket dict \"ok\" str insert \"no\" str insert either] 'tcp-close [socket] [] 'tcp-listen [int] [dict \"ok\" socket insert \"no\" str insert either]\n"
    "'tcp-accept [socket] [socket dict \"ok\" socket insert \"no\" str insert either]\n"
    "'tls-connect [str int] [dict \"ok\" socket insert \"no\" str insert either]\n"
    "'clear [int] [] 'pixel [int int int] [] 'fill-rect [int int int int int] []\n"
    "'play [dict \"rate\" int insert \"pcm\" str insert rec] [] 'queued [] [int]\n";

/* ---- signatures ----
   A signature is two lists of types, ins then outs, bottom first: `[int] [int] effect`. A type is postfix
   code over the prelude's type words, and the checker reads it here without running it. Names are per
   signature: the same 'a is one variable, and 's rest names a stack's rest. TYPES uses the same notation. */
/* at: each name's first use. */
typedef struct { uint32_t name[64]; int term[64]; uint8_t kind[64]; Token *at[64]; int n; } TyNames;
#define TY_DIE(t, ...) do { current_loc = LOC_PACK((t)->fid, (t)->line, (t)->col); die(__VA_ARGS__); } while (0)
/* kind K_TAG names a tag set's row: a K_RVAR apart from the record rows of the same name. */
static int ty_named(TyNames *nm, uint32_t name, int kind, Token *tok) {
    for (int k = 0; k < nm->n; k++) if (nm->name[k] == name && nm->kind[k] == kind) return nm->term[k];
    if (nm->n == 64) TY_DIE(tok, "type annotation: '%s is the 65th name in this signature, and a signature holds at most 64. Split the word into smaller words.", sym_name(name));
    int t = ty_new(kind == K_TAG ? K_RVAR : kind, 0, 0, 0); nm->name[nm->n] = name; nm->at[nm->n] = tok; nm->term[nm->n] = t; nm->kind[nm->n++] = (uint8_t)kind; return t;
}
static int ty_word_is(Token *t, const char *w) { return t->tag == TOK_WORD && strcmp(sym_name(t->as.sym), w) == 0; }
/* What a type literal's code leaves, item by item. A type keeps the name var or copy gave it plus one,
   for a "_" key. A dict is a chain of fields in tyf, newest first; -1 is empty. A list is its [ token. */
enum { TI_TYPE, TI_SYM, TI_KEY, TI_DICT, TI_LIST, TI_REST, TI_NUM };
/* A TyNames kind: a name that `as` gave its type, which no later var or copy may take. */
enum { TN_AS = 255 };
typedef struct { int kind, t, tok; uint32_t sym; } TyItem;
/* TYPES is being read: only there may a list's length have a name. */
static int ty_in_table;
static TyItem *tyi; static int tyi_n, tyi_cap;
static struct { uint32_t key; int t, next; } *tyf; static int tyf_n, tyf_cap;
static void tyi_push(int kind, int t, uint32_t sym, int tok) {
    if (tyi_n == tyi_cap) { tyi_cap = tyi_cap ? 2*tyi_cap : 64; tyi = realloc(tyi, (size_t)tyi_cap * sizeof *tyi); if (!tyi) die("type checker: out of memory for %d type items", tyi_cap); }
    tyi[tyi_n++] = (TyItem){kind, t, tok, sym};
}
/* The top item, which must be kind: word's message says what it takes. */
static TyItem ty_take(int base, int kind, Token *t, const char *takes) {
    static const char *noun[] = {"a type", "a 'name", "a \"key\"", "a dict of types", "a [...] list", "a stack rest", "a number"};
    if (tyi_n == base) TY_DIE(t, "type annotation: %s, but nothing is before it.", takes);
    if (tyi[tyi_n-1].kind != kind) TY_DIE(t, "type annotation: %s, but %s is before it.", takes, noun[tyi[tyi_n-1].kind]);
    return tyi[--tyi_n];
}
static int ty_list(Token *toks, int open, TyNames *nm, int rest, int inherit, int in);
static int ty_names_rest(Token *toks, int open) {
    return toks[open].span > 2 && toks[open+1].tag == TOK_SYM && (ty_word_is(&toks[open+2], "rest") || ty_word_is(&toks[open+2], "sealed"));
}
/* `[ins] [outs]` as a body type. A side without a named rest runs on rest, or for 0 on one fresh rest.
   inherit: a body type inside runs on its side's rest, as in a program's signature; TYPES' are fresh.
   in: the list holding this body type is one the word takes, so the body's outs are what the word
   takes and its ins what the word gives. A signature's own lists sit in neither (in 0). */
static int ty_fn_lists(Token *toks, int ins, int outs, TyNames *nm, int rest, int inherit, int in) {
    if (ty_names_rest(toks, ins) != ty_names_rest(toks, outs))
        TY_DIE(&toks[ty_names_rest(toks, ins) ? outs : ins], "type annotation: one list names its stack rest and the other does not, so they would run on two stacks. Name it in both, as in ['s rest int] ['s rest int], or in neither.");
    if (!rest) rest = ty_svar();
    int a = ty_list(toks, ins, nm, rest, inherit, !in), b = ty_list(toks, outs, nm, rest, inherit, in);
    return ty_new(K_FN, a, b, 0);
}
/* A "_" key's name is a row's, apart from value variables, so a whole signature uses it only there:
   'r var in "_" makes a value variable that nothing else may reach. */
static void ty_rows_apart(int fn, TyNames *nm, Token *tok) {
    for (int k = 0; k < nm->n; k++) if (nm->kind[k] == K_RVAR || nm->kind[k] == K_TAG)
        for (int v = 0; v < nm->n; v++) if (nm->kind[v] == K_VAR && nm->name[v] == nm->name[k] && ty_reaches(fn, ty_find(nm->term[v])))
            TY_DIE(tok, "type annotation: '%s names the open rest of a record or tag set, and a value elsewhere in this signature. Give each its own name.", sym_name(nm->name[k]));
}
/* One list of types as a stack: its rest, then each type pushed on it. in: the word takes these
   values, so a tag set's tags may be absent, as the caller's value decides (OCaml's [< ...]); a tag
   set the word gives may carry each of its tags. */
static int ty_list(Token *toks, int open, TyNames *nm, int rest, int inherit, int in) {
    c_stack_check("while reading a type annotation");
    /* a dict's fields live only while its list is read: a dict left over is an error */
    int close = open + toks[open].span, base = tyi_n, fields = tyf_n;
    for (int j = open + 1; j < close; j++) {
        Token *t = &toks[j];
        if (t->tag == TOK_SYM) { tyi_push(TI_SYM, 0, t->as.sym, j); continue; }
        if (t->tag == TOK_LBRACKET) { tyi_push(TI_LIST, 0, 0, j); j += t->span; continue; }
        if (t->tag == TOK_INT && j + 1 < close && ty_word_is(&toks[j+1], "long")) {
            if (t->as.i < 0 || t->as.i >= LEN_ANY) TY_DIE(t, "type annotation: long takes the fewest elements the list holds, from 0 to %d, not %lld.", LEN_ANY - 1, (long long)t->as.i);
            tyi_push(TI_NUM, (int)t->as.i, 0, j); continue; }
        if (t->tag == TOK_STRING) {
            const unsigned char *nul = t->as.str.len ? memchr(t->as.str.b, 0, (size_t)t->as.str.len) : NULL;
            if (nul) TY_DIE(t, "type annotation: this key holds a NUL byte at offset %d, but a key names a field or a tag, as in \"x\". Drop the \\0.", (int)(nul - t->as.str.b));
            current_loc = LOC_PACK(t->fid, t->line, t->col); tyi_push(TI_KEY, 0, sym_intern(t->as.str.len ? (const char *)t->as.str.b : ""), j); continue; }
        if (t->tag != TOK_WORD) TY_DIE(t, "type annotation: a type is written with type words, as in int, 'a var, int 'list tag or [int] [int] fn, not a literal.");
        const char *w = sym_name(t->as.sym);
        int k = !strcmp(w, "int") ? K_INT : !strcmp(w, "float") ? K_FLOAT : !strcmp(w, "sym") ? K_SYM : !strcmp(w, "socket") ? K_SOCK : !strcmp(w, "str") ? K_LIST : -1;
        if (k >= 0) tyi_push(TI_TYPE, k == K_LIST ? ty_str(in ? LEN_ANY : 0) : ty_new(k, 0, 0, 0), 0, j);
        else if (!strcmp(w, "var") || !strcmp(w, "copy")) {
            int copy = !strcmp(w, "copy");
            TyItem s = ty_take(base, TI_SYM, t, copy ? "copy takes a 'name, as in 'a copy" : "var takes a 'name, as in 'a var");
            for (int n = 0; n < nm->n; n++) if (nm->name[n] == s.sym && nm->kind[n] == TN_AS)
                TY_DIE(t, "type annotation: '%s already names a recursive type here, through as. Give this variable another name.", sym_name(s.sym));
            int v = ty_named(nm, s.sym, K_VAR, t); if (copy) ty[v].prot |= P_COPY;
            tyi_push(TI_TYPE, v, s.sym + 1, j); }
        else if (!strcmp(w, "rest") || !strcmp(w, "sealed")) {
            int sealed = !strcmp(w, "sealed");
            TyItem s = ty_take(base, TI_SYM, t, sealed ? "sealed takes a 'name, as in 'r sealed" : "rest takes a 'name, as in 's rest");
            if (tyi_n != base) TY_DIE(t, "type annotation: a stack rest comes first in its list, as in ['s rest int].");
            int fresh = nm->n, v = ty_named(nm, s.sym, K_SVAR, t);
            if (nm->n > fresh) ty[v].sealed = (uint8_t)sealed;
            else if (ty[v].sealed != sealed) TY_DIE(t, "type annotation: '%s is %s here but %s elsewhere in this signature. Give each its own name.", sym_name(s.sym), w, sealed ? "rest" : "sealed");
            tyi_push(TI_REST, v, 0, j); }
        else if (!strcmp(w, "tag")) {
            TyItem c = ty_take(base, TI_SYM, t, "a type's tag is 'list, 'dict or 'box, as in int 'list tag");
            const char *cn = sym_name(c.sym);
            int ck = !strcmp(cn, "list") ? K_LIST : !strcmp(cn, "dict") ? K_DICT : !strcmp(cn, "box") ? K_BOX : -1;
            if (ck < 0) TY_DIE(t, "type annotation: a type's tag is 'list, 'dict or 'box, not '%s. A tag set is a dict of types, as in dict \"%s\" int insert either.", cn, cn);
            TyItem e = ty_take(base, TI_TYPE, t, "'list, 'dict and 'box tag a type, as in int 'list tag");
            tyi_push(TI_TYPE, ck == K_LIST ? ty_list_of(e.t, in ? LEN_ANY : 0) : ty_new(ck, e.t, 0, 0), 0, j); }
        else if (!strcmp(w, "long")) {
            /* what the word takes must be this long, and what it gives is */
            const char *takes = "long takes a list type and the fewest elements it holds, as in int 'list tag 3 long";
            int named = ty_in_table && tyi_n > base && tyi[tyi_n-1].kind == TI_SYM;
            TyItem n = ty_take(base, named ? TI_SYM : TI_NUM, t, takes), l = ty_take(base, TI_TYPE, t, takes);
            if (ty[l.t].kind != K_LIST) TY_DIE(t, "type annotation: %s, but the type before it is not a list.", takes);
            int len = named ? ty_named(nm, n.sym, K_LEN, t) : in ? ty_len(LEN_ANY, n.t) : ty_len(n.t, 0);
            if (named) { ty[len].a = ty[len].c = LEN_ANY; ty[len].prot = P_OPEN; }
            ty[l.t].b = len; tyi_push(TI_TYPE, l.t, 0, j); }
        else if (!strcmp(w, "fn")) {
            const char *takes = "fn takes two lists of types, ins then outs, as in [int] [int] fn";
            TyItem outs = ty_take(base, TI_LIST, t, takes), ins = ty_take(base, TI_LIST, t, takes);
            int side = tyi_n > base && tyi[base].kind == TI_REST ? tyi[base].t : rest;
            tyi_push(TI_TYPE, ty_fn_lists(toks, ins.tok, outs.tok, nm, inherit ? side : 0, inherit, in), 0, j); }
        else if (!strcmp(w, "dict")) tyi_push(TI_DICT, -1, 0, j);
        else if (!strcmp(w, "insert")) {
            const char *takes = "insert takes a dict of types, a \"key\" and a type, as in dict \"x\" int insert";
            TyItem v = ty_take(base, TI_TYPE, t, takes), key = ty_take(base, TI_KEY, t, takes), d = ty_take(base, TI_DICT, t, takes);
            for (int f = d.t; f >= 0; f = tyf[f].next) if (tyf[f].key == key.sym) TY_DIE(t, "type annotation: \"%s\" is given twice in one dict of types. Each key names one field or tag.", sym_name(key.sym));
            if (key.sym == S_WILD && !v.sym) TY_DIE(t, "type annotation: the \"_\" key holds the open rest of a record or tag set, so its value is a name, as in \"_\" 'r var insert.");
            if (tyf_n == tyf_cap) { tyf_cap = tyf_cap ? 2*tyf_cap : 64; tyf = realloc(tyf, (size_t)tyf_cap * sizeof *tyf); if (!tyf) die("type checker: out of memory for %d fields", tyf_cap); }
            tyf[tyf_n].key = key.sym; tyf[tyf_n].t = key.sym == S_WILD ? (int)v.sym - 1 : v.t; tyf[tyf_n].next = d.t;
            tyi_push(TI_DICT, tyf_n++, 0, d.tok); }
        else if (!strcmp(w, "rec") || !strcmp(w, "either")) {
            int either = !strcmp(w, "either");
            TyItem d = ty_take(base, TI_DICT, t, either ? "either takes a dict of types, one per tag, as in dict \"ok\" int insert either" : "rec takes a dict of types, one per field, as in dict \"x\" int insert rec");
            /* "_" names the open rest; the fields go on it in the order they were inserted */
            int row = ty_new(K_RNIL, 0, 0, 0);
            for (int f = d.t; f >= 0; f = tyf[f].next) if (tyf[f].key == S_WILD) {
                int v = ty_named(nm, (uint32_t)tyf[f].t, K_VAR, t); row = ty_named(nm, (uint32_t)tyf[f].t, either ? K_TAG : K_RVAR, t); ty[row].prot |= ty[v].prot & P_COPY; }
            for (int f = d.t; f >= 0; f = tyf[f].next) if (tyf[f].key != S_WILD)
                row = ty_new(K_REXT, either ? ty_tag_label(tyf[f].key, ty_new(in ? K_VAR : K_PRESENT, 0, 0, 0)) : ty_tag_label(tyf[f].key, 0), tyf[f].t, row);
            tyi_push(TI_TYPE, ty_new(either ? K_TAG : K_REC, row, 0, 0), 0, j); }
        else if (!strcmp(w, "as")) {
            const char *takes = "as takes a type and the 'name it uses for itself, as in T 'l as";
            TyItem l = ty_take(base, TI_SYM, t, takes), e = ty_take(base, TI_TYPE, t, takes);
            int n = 0;
            while (n < nm->n && !(nm->name[n] == l.sym && (nm->kind[n] == K_VAR || nm->kind[n] == TN_AS))) n++;
            if (n < nm->n && nm->kind[n] == TN_AS) TY_DIE(t, "type annotation: '%s already names a recursive type here. Give each recursive type its own name.", sym_name(l.sym));
            int v = n < nm->n ? ty_find(nm->term[n]) : -1;
            if (v < 0 || !ty_reaches(e.t, v)) TY_DIE(t, "type annotation: '%s as names a type that never uses '%s var. Drop as, or use '%s var inside the type.", sym_name(l.sym), sym_name(l.sym), sym_name(l.sym));
            if (v == ty_find(e.t)) TY_DIE(t, "type annotation: '%s as names '%s var itself. as names a type that holds '%s var inside a tag, as in dict \"nil\" int insert \"next\" '%s var insert either '%s as.", sym_name(l.sym), sym_name(l.sym), sym_name(l.sym), sym_name(l.sym), sym_name(l.sym));
            /* Outside its type the name would be one term with it, so a length would be both taken and given, and checked on neither side. */
            int from = tyi_n == base ? open : tyi[tyi_n-1].tok + toks[tyi[tyi_n-1].tok].span;
            if (nm->at[n] <= &toks[from]) TY_DIE(nm->at[n], "type annotation: '%s var is used before the type that '%s as names. '%s has a meaning only inside that type: write the whole type here too, with a name of its own.", sym_name(l.sym), sym_name(l.sym), sym_name(l.sym));
            if (ty_unify(v, e.t)) TY_DIE(t, "type annotation: '%s cannot name this type: %s.", sym_name(l.sym), ty_why);
            nm->kind[n] = TN_AS; tyi_push(TI_TYPE, e.t, 0, j); }
        else TY_DIE(t, "type annotation: unknown type word '%s'. A type is int, float, sym, str, socket, 'a var, 'a copy, T 'list tag, T 'list tag 3 long, T 'dict tag, T 'box tag, [ins] [outs] fn, a dict of types with rec or either, or T 'l as.", w);
    }
    int s = rest, k = base;
    if (k < tyi_n && tyi[k].kind == TI_REST) s = tyi[k++].t;
    for (; k < tyi_n; k++) {
        Token *t = &toks[tyi[k].tok];
        switch (tyi[k].kind) {
        case TI_TYPE: s = ty_new(K_SCONS, tyi[k].t, s, 0); break;
        case TI_SYM: TY_DIE(t, "type annotation: '%s alone is a symbol. A type variable is '%s var, or '%s copy when the body may copy or drop it.", sym_name(tyi[k].sym), sym_name(tyi[k].sym), sym_name(tyi[k].sym));
        case TI_KEY: TY_DIE(t, "type annotation: a \"key\" goes into a dict of types with insert, as in dict \"x\" int insert rec.");
        case TI_DICT: TY_DIE(t, "type annotation: a dict of types is a type once rec or either follows it.");
        case TI_NUM: TY_DIE(t, "type annotation: a number is a list's length, written after its type, as in int 'list tag 3 long.");
        default: TY_DIE(t, "type annotation: a [...] list inside a type is a body's ins or outs, as in [int] [int] fn.");
        }
    }
    tyi_n = base; tyf_n = fields; return s;
}
static void ty_held_copy(int t, Token *tok);
/* A signature says this type is copyable: its variables and open tag sets are, and so are the payloads
   of the tags it names. */
static void ty_mark_copy(int t, Token *tok) {
    t = ty_find(t);
    if (ty[t].kind == K_VAR) { ty[t].prot |= P_COPY; return; }
    if (ty[t].kind != K_TAG) return;
    int r = ty_find(ty[t].a);
    for (int hops = -ty_n; ty[r].kind == K_REXT; r = ty_rest(r, &hops))
        if (ty_need(ty[r].b)) TY_DIE(tok, "type annotation: this type is copyable, but tag '%s holds %s", sym_name(ty[ty[r].a].sym), ty_why);
    if (ty[r].kind == K_RVAR) ty[r].prot |= P_COPY;
}
/* A scheme: a signature parsed at a deeper level and generalized. */
static int ty_scheme(Token *toks, int ins, int outs) {
    TyNames nm = {0}; ty_level++;
    /* held_copy's unify makes variables at this level, so it runs before the level drops: a variable
       made outside would pull the signature's own variables out of the generalization */
    int t = ty_fn_lists(toks, ins, outs, &nm, 0, 1, 0); ty_held_copy(t, &toks[ins]); ty_level--; ty_rows_apart(t, &nm, &toks[ins]); ty_generalize(t); return t;
}
/* A signature instance whose variables only stand for themselves: a body must work for all of them,
   including every stack a body type in it names. ty_unrigid frees them once the check is done. */
static int *ty_rigid_vars, ty_rigid_n, ty_rigid_cap;
/* Signatures nest (a word defined in a word's body), so the rigid variables form a stack: mark is where
   this signature's start, and ty_unrigid(mark) frees them. */
static int ty_rigid(int scheme, int *mark) {
    int t = ty_instantiate(scheme);
    if (ty_rigid_n + ty_memo_n > ty_rigid_cap) { ty_rigid_cap = 2*(ty_rigid_n + ty_memo_n); ty_rigid_vars = realloc(ty_rigid_vars, (size_t)ty_rigid_cap * sizeof(int)); if (!ty_rigid_vars) die("type checker: out of memory for %d signature variables", ty_rigid_cap); }
    *mark = ty_rigid_n;
    for (int k = 0; k < ty_memo_n; k++) {
        int x = ty_memo_to[k]; ty_rigid_vars[ty_rigid_n++] = x;
        if (ty[x].kind != K_LEN) { ty[x].rigid = 1; continue; }
        /* The body may ask of a list it takes only what the signature asks, kept in sym for ty_unrigid; a list it gives must
           be as long as the signature says. A list it takes promises LEN_ANY; P_OPEN would not tell them apart, as `'l as` opens
           every length in its type. */
        if (ty[x].a == LEN_ANY) ty[x].sym = (uint32_t)(ty[x].c = ty[x].b); else { ty[x].sym = LEN_ANY; ty[x].b = ty[x].a; } }
    return ty_find(t);
}
static void ty_unrigid(int mark) {
    while (ty_rigid_n > mark) { int x = ty_rigid_vars[--ty_rigid_n]; if (ty[x].kind == K_LEN) ty[ty_find(x)].c = LEN_ANY; else ty[x].rigid = 0; }
    /* a length may have met one of a signature around this one, whose limit still holds */
    for (int k = 0; k < ty_rigid_n; k++) { int x = ty_rigid_vars[k]; if (ty[x].kind != K_LEN) continue; int l = ty_find(x); if ((int)ty[x].sym < ty[l].c) ty[l].c = (int)ty[x].sym; }
}

/* ---- names ---- */
/* word: 0 a value, 1 a word, 2 the word whose body is being checked. declared: `'name [ins] [outs] effect`
   without its body yet. depth: how many bodies deep the name was bound (0: the top level). */
/* lit: one more than the token index of the int literal the name is bound to, or 0. */
typedef struct { uint32_t sym; int ty, word, line, declared, depth, lit; } TyBind;
static TyBind *tyb; static int tyb_n, tyb_cap, tyb_prelude;
static int ty_builtin[SYM_MAX];
static int tyb_find(uint32_t sym) { for (int k = tyb_n - 1; k >= 0; k--) if (tyb[k].sym == sym) return k; return -1; }
static int ty_body_depth;
static void tyb_push(uint32_t sym, int t, int word, int line) {
    if (tyb_n == tyb_cap) { tyb_cap = tyb_cap ? 2*tyb_cap : 1024; tyb = realloc(tyb, (size_t)tyb_cap * sizeof(TyBind)); if (!tyb) die("type checker: out of memory for %d names", tyb_cap); }
    tyb[tyb_n++] = (TyBind){sym, t, word, line, 0, ty_body_depth, 0};
}
static int ty_in_prelude;
/* The int written at token i, as a literal or by the name of one: 0 when it is neither. */
static int ty_int_at(Token *toks, int i, int64_t *n) {
    if (i < 0) return 0;
    if (toks[i].tag == TOK_WORD) { int b = tyb_find(toks[i].as.sym); if (b < 0 || !tyb[b].lit) return 0; i = tyb[b].lit - 1; }
    *n = toks[i].as.i; return toks[i].tag == TOK_INT;
}
/* The name at token i pushes a bound list that a later `get` takes, and no word between can reach it, so the
   evaluator may lend the list to that `get` rather than copy it. n counts the values above the list. Every token
   between is a literal, a bound value's name, or a word whose type takes at most n values, leaves the stack below
   them as it was, and takes no body that runs on that stack. A bracket, `let` or a word still being defined
   ends the walk, and so do 64 tokens, which bounds the work on a long run of names.
   NOTE: Prove it here and mark the name. Alternative: a list value that a lookup always borrows. It needs every
   primitive to know a borrowed list, and a rule for one that outlives its frame. */
static int ty_borrows(Token *toks, int i, int end) {
    int n = 0;
    if (i + 2 < end && ty_word_is(&toks[i+1], "swap") && ty_word_is(&toks[i+2], "get")) return 1;
    for (int j = i + 1; j < end && j <= i + 64; j++) {
        Token *t = &toks[j];
        if (t->tag <= TOK_SYM || t->tag == TOK_STRING) { n++; continue; }
        if (t->tag != TOK_WORD) return 0;
        uint32_t w = t->as.sym; int f = ty_builtin[w], ins, outs;
        if (n == 1 && ty_word_is(t, "get")) return 1;
        if (w == S_AT) { if (n < 2) return 0; n--; continue; }
        if (!f) { int b = tyb_find(w); if (b < 0 || tyb[b].word == 2) return 0; if (!tyb[b].word) { n++; continue; } f = tyb[b].ty; }
        f = ty_find(f); if (ty[f].kind != K_FN) return 0;
        ins = ty_depth(ty[f].a); outs = ty_depth(ty[f].b); int rest = ty_tail(ty[f].a);
        if (ins > n || rest != ty_tail(ty[f].b) || ty[rest].kind != K_SVAR || ty[rest].level != GENERIC) return 0;
        for (int x = ty_find(ty[f].a), hops = -ty_n; ty[x].kind == K_SCONS; x = ty_rest(x, &hops)) if (ty_reaches(ty[x].a, rest)) return 0;
        n += outs - ins;
    }
    return 0;
}
/* The end of the program's tokens, for a look ahead past the range being checked. */
static int ty_tok_end;
static void ty_err(int line, const char *fmt, ...);
/* A read past this dies: a string holds no more. A regular file past it dies before any byte is read. */
#define READ_MAX PACK_MAX
/* Error path only: names the first examples/lib file that defines `'word let`, so the message can say what to cat.
   Any failure (no directory, unreadable file, file past READ_MAX, past 256 files) just finds nothing.
   The hint is a text search for `'word let` under examples/lib in the working directory. Alternative: an index built by make, which costs a build step and a generated file. */
static const char *lib_defining(const char *word) {
    static char out[512];
    out[0] = 0;
    DIR *d = opendir("examples/lib");
    if (!d) return out;
    char needle[256]; int nl = snprintf(needle, sizeof needle, "'%s let", word), seen = 0;
    if (nl <= 0 || nl >= (int)sizeof needle) { closedir(d); return out; }
    struct dirent *de;
    while ((de = readdir(d)) && seen < 256) {
        size_t n = strlen(de->d_name);
        if (n < 6 || strcmp(de->d_name + n - 5, ".slap")) continue;
        seen++;
        char path[512]; if (snprintf(path, sizeof path, "examples/lib/%s", de->d_name) >= (int)sizeof path) continue;
        struct stat st; if (stat(path, &st) || !S_ISREG(st.st_mode) || st.st_size > READ_MAX) continue;
        FILE *f = fopen(path, "rb"); if (!f) continue;
        char *buf = malloc((size_t)st.st_size + 1);
        size_t got = buf ? fread(buf, 1, (size_t)st.st_size, f) : 0; fclose(f);
        int hit = 0;
        if (buf) { buf[got] = 0;
            for (char *q = buf; (q = strstr(q, needle)); q += nl) {
                char after = q[nl];
                if (!(after == '_' || after == '-' || isalnum((unsigned char)after))) { hit = 1; break; } } }
        free(buf);
        if (hit) { memcpy(out, path, strlen(path) + 1); break; }
    }
    closedir(d);
    return out;
}
/* Forward declarations waiting for their body, per body depth: code that runs in that scope before the
   body is bound may call the word. */
static int *ty_pending, ty_pending_cap;
static void ty_pending_add(int depth, int d) {
    if (depth >= ty_pending_cap) { int old = ty_pending_cap; ty_pending_cap = 2*depth + 16; ty_pending = realloc(ty_pending, (size_t)ty_pending_cap * sizeof(int));
        if (!ty_pending) die("type checker: out of memory for %d scopes", ty_pending_cap); memset(ty_pending + old, 0, (size_t)(ty_pending_cap - old) * sizeof(int)); }
    ty_pending[depth] += d;
}
/* The outermost scope the code being checked runs in: a [...] or {...} literal's code runs where it is
   written, so it runs in the scopes around it too. */
static int ty_runs_floor;
/* Code about to run a user word, or a body: refused in a scope whose declared words have no body yet. */
static void ty_runs(const char *who, int line) {
    for (int d = ty_runs_floor; d <= ty_body_depth; d++) if (d < ty_pending_cap && ty_pending[d] > 0)
        for (int k = tyb_n - 1; k >= 0; k--) if (tyb[k].declared && tyb[k].depth == d) {
            ty_err(line, "'%s' runs code here, but '%s' is declared on line %d and not defined yet, so that code may call it. Define '%s' first.", who, sym_name(tyb[k].sym), tyb[k].line, sym_name(tyb[k].sym)); return; }
}
/* User code never rebinds a name: a word or value already visible, a primitive, or a form. A declared
   word is defined by a body in the declaration's own scope. */
static int ty_redefined(uint32_t sym, int line, int define) {
    if (ty_in_prelude) return 0;
    /* words the runtime reads as forms, not bindings */
    if (sym == S_LET || sym == S_EFFECT || sym == S_TAG || sym == S_CASE
        || sym == S_ON || sym == S_SHOW || sym == S_AT || sym == S_INTO || sym == S_EDIT || sym == S_LONG) { ty_err(line, "'%s' is already defined: it is a built-in word. Pick another name.", sym_name(sym)); return 1; }
    int b = tyb_find(sym);
    if (b >= 0 && tyb[b].declared && (!define || tyb[b].depth != ty_body_depth)) {
        ty_err(line, "'%s' is declared as a word on line %d, so it is defined by a body written before its name in the same scope: `(...) '%s let`.", sym_name(sym), tyb[b].line, sym_name(sym)); return 1; }
    if (b >= 0 && tyb[b].declared) return 0;
    if (b >= 0 && b >= tyb_prelude) { ty_err(line, "'%s' is already defined (first defined on line %d). Names are never rebound; pick another name.", sym_name(sym), tyb[b].line); return 1; }
    if (b >= 0 || ty_builtin[sym]) { ty_err(line, "'%s' is already defined: it is a built-in word. Pick another name.", sym_name(sym)); return 1; }
    return 0;
}
/* Forward declarations still waiting for their body when their scope ends. */
static void ty_undefined(int from) {
    for (int k = from; k < tyb_n; k++) if (tyb[k].declared) ty_err(tyb[k].line, "'%s' is declared here but never defined. Write its body before the end of this scope: `(...) '%s let`.", sym_name(tyb[k].sym), sym_name(tyb[k].sym));
}

/* ---- inference ---- */
static int ty_cur, ty_errors;
#define MAX_HANDLERS 16
/* ty_on_kind: what a handler takes: 0 an int, 1 x and y, 2 w and h, 3 a str. */
static int ty_on[MAX_HANDLERS], ty_on_line[MAX_HANDLERS], ty_on_kind[MAX_HANDLERS], ty_on_n, ty_shown;
static void ty_err(int line, const char *fmt, ...) {
    ty_errors++; int fid = LOC_FID(current_loc); const char *f = src_files[fid];
    va_list ap; va_start(ap, fmt);
    fprintf(stderr, "\n-- TYPE ERROR %s:%d ", f, line);
    int hl = 15 + (int)strlen(f) + 10; for (int i = hl; i < 60; i++) fputc('-', stderr);
    fprintf(stderr, "\n\n    "); vfprintf(stderr, fmt, ap); fprintf(stderr, "\n\n"); va_end(ap);
    print_source_line(stderr, fid, line, 0); fprintf(stderr, "\n");
}
static void ty_push(int t) { ty_cur = ty_new(K_SCONS, t, ty_cur, 0); }
static const char *ty_at_word = "this";
static int ty_pop(void) {
    int top = ty_find(ty_cur);
    if (ty[top].kind == K_SCONS) { ty_cur = ty[top].b; return ty[top].a; }
    int v = ty_var(), r = ty_svar();
    if (ty_unify(ty_cur, ty_new(K_SCONS, v, r, 0))) { ty_err(LOC_LINE(current_loc), "'%s' takes more values than the stack holds here.", ty_at_word); return v; }
    ty_cur = r; return v;
}
/* The stack `in` that code takes meets the stack `at` it gets. A cell of `in` with no name claims nothing about
   the symbol it takes, so the two cells stay apart: the one in `at` keeps its name, which a {...} literal may have
   read. A named cell and the rest do meet. */
static int ty_meet(int in, int at) {
    in = ty_find(in); at = ty_find(at);
    while (in != at && ty[in].kind == K_SCONS && !ty[in].sym && ty[at].kind == K_SCONS) {
        if (ty_unify(ty[in].a, ty[at].a)) return 1;
        in = ty_find(ty[in].b); at = ty_find(ty[at].b); }
    return ty_unify(in, at);
}
static void ty_apply(int scheme, const char *who, int line, int user) {
    int n0 = ty_n, f = ty_find(ty_instantiate(scheme)), body = user;
    for (int x = ty_find(ty[f].a), hops = -ty_n; !body && ty[x].kind == K_SCONS; x = ty_rest(x, &hops)) body = ty[ty_find(ty[x].a)].kind == K_FN;
    if (body) ty_runs(who, line);
    /* The instance is the nodes from n0 up. A failed unify binds some of them, so a copy of them lets the message show the word's type unbound, with the names ty_why used. */
    static Ty *snap; static int snap_cap; int n1 = ty_n - n0;
    if (n1 > snap_cap) { snap_cap = 2 * n1; snap = realloc(snap, (size_t)snap_cap * sizeof(Ty)); if (!snap) die("type checker: out of memory for %d types", snap_cap); }
    memcpy(snap, ty + n0, (size_t)n1 * sizeof(Ty)); ty_print_count = 0;
    if (ty_meet(ty[f].a, ty_cur)) {
        Ty *failed = malloc((size_t)(n1 + 1) * sizeof(Ty)); if (!failed) die("type checker: out of memory for %d types", n1);
        memcpy(failed, ty + n0, (size_t)n1 * sizeof(Ty)); memcpy(ty + n0, snap, (size_t)n1 * sizeof(Ty));
        char want[TY_SHOW_MAX] = "", before[TY_SHOW_MAX]; int n = ty_depth(ty[f].a);
        /* A body type in the inputs may run on the word's own rest (dip, repeat). A pasted signature must then name it, so the message does. */
        int tv = ty_tail(ty[f].a), tail = ty[tv].kind, named = 0;
        if (tail == K_SVAR && !ty[tv].sealed) { int x = ty_find(ty[f].a); for (int k = 0; k < n && !named; k++, x = ty_find(ty[x].b)) named = ty_reaches(ty[x].a, tv); }
        if (named) { char v[16]; ty_print_var(v, sizeof v, tv); snprintf(want, sizeof want, "%s rest ", v); }
        ty_show_top(want + strlen(want), sizeof want - strlen(want), ty[f].a, n);
        memcpy(ty + n0, failed, (size_t)n1 * sizeof(Ty)); free(failed); ty_show_top(before, sizeof before, ty_cur, n);
        /* A value bound with let has one type, so once a use fixes a bound body's stack depth, it runs only there. */
        char hint[512] = "";
        for (int x = ty_find(ty_cur), k = ty_depth_why ? n : 0; !hint[0] && k-- > 0 && ty[x].kind == K_SCONS; x = ty_find(ty[x].b)) {
            int v = ty_find(ty[x].a);
            if (ty[v].kind != K_FN || ty[ty_tail(ty[v].a)].kind == K_SVAR) continue;
            for (int b = tyb_n - 1; b >= 0; b--) if (!tyb[b].word && ty_find(tyb[b].ty) == v) {
                snprintf(hint, sizeof hint, "\n    '%s' is a body bound with let, and a body bound with let runs at one stack depth. Bound with its body written in place, `(...) '%s let`, it is a word, which runs at any depth.", sym_name(tyb[b].sym), sym_name(tyb[b].sym)); break; }
        }
        /* A word whose input ends in an empty stack takes exactly its inputs, so a longer stack fails it too. */
        int m = ty_depth(ty_cur), exact = 0;
        if (tail == K_SNIL && m > n && !strncmp(ty_why, "the stack is shorter", 20)) { exact = 1;
            snprintf(ty_why, sizeof ty_why, "'%s' takes exactly %d value%s, but the stack holds %s%d", who, n, n == 1 ? "" : "s", ty[ty_tail(ty_cur)].kind == K_SNIL ? "" : "at least ", m); }
        int lit = ty_tail(ty_cur);
        if (ty[lit].kind == K_SNIL && ty[lit].sym && !strncmp(ty_why, "the stack is shorter", 20)) snprintf(ty_why, sizeof ty_why, "the code in a [...] or {...} literal starts from an empty stack, so it cannot take values from below the literal");
        if (n) ty_err(line, "'%s' takes %s\n    but the stack has %s\n    %s.%s", who, want, before, ty_why, hint);
        else if (exact) ty_err(line, "%s.%s", ty_why, hint);
        else ty_err(line, "'%s' takes nothing\n    %s.%s", who, ty_why, hint);
        ty_cur = ty[f].b; return;
    }
    ty_cur = ty[f].b;
}
static void ty_range(Token *toks, int i, int end);
/* A word's own calls inside its body (TyBind.word == 2): each call gets a fresh type, checked against
   the body's once the body is known. */
/* A call belongs to the word it calls (its binding's index) and is made at that word's body level, so
   a word defined inside the body does not generalize it. */
static struct { int call, line, owner; } *ty_rec; static int ty_rec_n, ty_rec_cap;
static int ty_subst(int t, int v, int w) { return ty_copy(t, v, w, ++ty_stamp, 0); }
/* The line where the body being checked first pushed a body as a value, or 0: from there its frame
   may be kept by a closure, so a let there may not bind a value that holds a body (ty_no_body). An
   in-place body (if, while, dip, pthen, case clauses) is part of the body around it; any other body
   starts its own count (ty_taint_new). The top level's frame is never freed, so an in-place body there
   starts its own count too. */
static int ty_taint, ty_taint_new;
/* in: the stack a signature says the body takes, or 0 for any. lit: a [...] or {...} literal's code, which
   runs where it is written. */
static int ty_body(Token *toks, int open, int close, int in, int lit) {
    int own = ty_taint_new || !ty_body_depth, taint = ty_taint; ty_taint_new = 0; if (own) ty_taint = 0;
    /* a literal's code starts on an empty stack; sym marks it for messages */
    if (lit) { in = ty_new(K_SNIL, 0, 0, 0); ty[in].sym = 1; }
    int saved = ty_cur, mark = tyb_n, floor = ty_runs_floor; ty_cur = in ? in : ty_svar(); in = ty_cur;
    c_stack_check("while checking nested bodies");
    ty_body_depth++; if (!lit) ty_runs_floor = ty_body_depth;
    ty_range(toks, open + 1, close); ty_body_depth--; ty_runs_floor = floor;
    ty_undefined(mark);
    int fn = ty_new(K_FN, in, ty_cur, 0); ty_cur = saved; tyb_n = mark;
    if (own) ty_taint = taint;
    return fn;
}
/* `(body) [ins] [outs] effect 'name let`: a word. Inside its body the word has one type (or its declared
   one); after, the type generalizes. */
static void ty_define(Token *toks, int open, int close, int sig_ins, int sig_outs, uint32_t name, int line) {
    ty_redefined(name, line, 1);
    int fwd = tyb_find(name);
    if (fwd >= 0 && !tyb[fwd].declared) fwd = -1;
    if (fwd >= 0 && sig_ins) { ty_err(line, "'%s' is declared on line %d with its signature, so its definition takes that one. Drop this second signature.", sym_name(name), tyb[fwd].line); sig_ins = 0; }
    int scheme = sig_ins ? ty_scheme(toks, sig_ins, sig_outs) : fwd >= 0 ? tyb[fwd].ty : 0, mark = tyb_n;
    if (fwd >= 0) { tyb[fwd].declared = 0; ty_pending_add(tyb[fwd].depth, -1); }
    ty_level++;
    /* for word 2, ty holds the body's level, where its own calls are made */
    tyb_push(name, scheme ? scheme : ty_level, scheme ? 1 : 2, line);
    int rmark = ty_rigid_n, want = scheme ? ty_rigid(scheme, &rmark) : 0;
    uint32_t defining = ty_defining; ty_defining = name + 1;
    int bt = ty_body(toks, open, close, want ? ty[want].a : 0, 0);
    /* Each call of the word inside its own body uses the body's type with its own stack rest, since a
       call may sit above more values than the body started on. The rest is fresh only when it will
       generalize; every other part of the type is the same at every call. */
    int keep = 0;
    for (int k = 0; k < ty_rec_n; k++) {
        if (ty_rec[k].owner != mark) { ty_rec[keep++] = ty_rec[k]; continue; }
        int inst = bt, tin = ty_tail(ty[bt].a), tout = ty_tail(ty[bt].b);
        if (ty[tin].kind == K_SVAR && ty[tin].level > ty_level - 1) inst = ty_subst(inst, tin, ty_svar());
        if (tout != tin && ty[tout].kind == K_SVAR && ty[tout].level > ty_level - 1) inst = ty_subst(inst, tout, ty_svar());
        /* A call must not bind the body's own stack rests: that would grow the body's type after inst was made.
           A body with a returning path ties its output rest to its input rest, and the occurs check refuses a call that changes the depth. */
        int ret = ty_find(tin) == ty_find(tout), call = ty_rec[k].call, bad;
        uint8_t rin = ty[tin].rigid, rout = ty[tout].rigid;
        if (ret) bad = ty_unify(call, inst);
        else {
            if (ty[tin].kind == K_SVAR) ty[tin].rigid = 1;
            if (ty[tout].kind == K_SVAR) ty[tout].rigid = 1;
            ty_rigid_rest = 0; bad = ty_unify(ty[call].a, ty[inst].a);
            if (bad && ty_rigid_rest) snprintf(ty_why, sizeof ty_why, "each call would need more values below it than the call before");
            else if (!bad && (ty_rigid_rest = 0, bad = ty_unify(ty[call].b, ty[inst].b)) && ty_rigid_rest) snprintf(ty_why, sizeof ty_why, "each call leaves a different number of values than the body leaves, so the body's output changes with every call");
            ty[tout].rigid = rout; ty[tin].rigid = rin; }
        if (bad) ty_err(ty_rec[k].line, "'%s' calls itself here with a stack its body does not take: %s.", sym_name(name), ty_why);
    }
    ty_rec_n = keep;
    if (want) { char a[TY_SHOW_MAX], b[TY_SHOW_MAX];
        /* shown before they meet, so the message names each variable once, in the types and in why */
        ty_print_count = 0; ty_show(a, sizeof a, want, 0); ty_show(b, sizeof b, bt, 0);
        if (ty_unify(want, bt)) {
            ty_err(line, "'%s' declares %s, but its body is %s: %s.", sym_name(name), a, b, ty_why); want = 0; } }
    ty_defining = defining;
    ty_level--; tyb_n = mark;
    ty_unrigid(rmark);
    if (want) { ty_generalize(want); scheme = want; }
    else if (!scheme) { ty_generalize(bt); scheme = bt; }
    tyb_push(name, scheme, 1, line);
}
/* `x {'tag (…) … '_ (…)} case`: each clause runs on its tag's payload, and a last '_ clause on x itself.
   The clause tags, each with its payload, are a row of x's type. Without '_ the row is closed, so every
   tag x may carry has a clause; with '_ it is open. */
static int ty_clause_mark[SYM_MAX], ty_clause_stamp;
static void ty_case(Token *toks, int open, int close, int line) {
    ty_runs("case", line); ty_at_word = "case";
    int s = ty_pop(), rest = ty_cur, out = ty_svar(), stamp = ++ty_clause_stamp, items = 0, tags = 0, wild = 0;
    /* the clause tags in clause order, each with a fresh payload: the clauses below walk the row by c */
    int row = 0, last = 0;
    ty_cur = out;
    for (int j = open + 1; j < close; j += toks[j].span + 1, items++) {
        if (items % 2) continue;
        if (toks[j].tag != TOK_SYM) { ty_err(toks[j].line, "a case clause key is a 'tag or '_, not this. Branch on other values with if."); return; }
        uint32_t tg = toks[j].as.sym;
        if (wild) { ty_err(toks[j].line, "the '_ clause takes every tag the others do not name, so it comes last."); return; }
        if (tg == S_WILD) { wild = j; continue; }
        if (ty_clause_mark[tg] == stamp) { ty_err(toks[j].line, "this case has two clauses for '%s.", sym_name(tg)); return; }
        ty_clause_mark[tg] = stamp; tags++;
        int x = ty_new(K_REXT, ty_tag_label(tg, ty_var()), ty_var(), 0);
        if (last) ty[last].c = x; else row = x;
        last = x;
    }
    if (items % 2) { ty_err(line, "case clauses come in pairs, a key and a body, but this list has %d items.", items); return; }
    if (!tags) { ty_err(line, "case needs a clause for at least one tag."); return; }
    /* dead: a clause key whose clause never runs, as a token index. On a set closed here, a clause for a tag
       the set lacks never runs, and neither does '_ once every tag has a clause. */
    int dead = 0, v = ty_find(s);
    if (ty[v].kind == K_TAG && ty[ty_tail(ty[v].a)].kind == K_RNIL) {
        int missing = 0, set_stamp = ++ty_clause_stamp;
        for (int x = ty_find(ty[v].a), hops = -ty_n; ty[x].kind == K_REXT; x = ty_rest(x, &hops)) if (!ty_absent(x)) { uint32_t l = ty[ty[x].a].sym; missing += ty_clause_mark[l] != stamp; ty_clause_mark[l] = set_stamp; }
        for (int j = open + 1; !dead && j < close; j += toks[j].span + 1, j += toks[j].span + 1) if (j != wild && ty_clause_mark[toks[j].as.sym] != set_stamp) dead = j;
        if (wild && !dead && !missing) dead = wild; }
    if (dead == wild && dead) { ty_err(toks[dead].line, "the clauses name every tag the value may carry, so the '_ clause never runs. Delete it."); return; }
    if (dead) { ty_err(toks[dead].line, "the value is never tagged '%s, so the clause for '%s never runs. Delete it.", sym_name(toks[dead].as.sym), sym_name(toks[dead].as.sym)); return; }
    { int end = ty_new(wild ? K_RVAR : K_RNIL, 0, 0, 0); ty[last].c = end; }
    if (ty_unify(ty_new(K_TAG, row, 0, 0), s)) { ty_err(line, "case cannot take this value: %s.%s", ty_why, ty[v].kind == K_TAG && !wild ? " A case without a last '_ clause names every tag the value may carry, and only those; a last '_ clause takes the rest." : ""); return; }
    for (int j = open + 1, x = row; j < close; ) {
        int key = j; j += toks[j].span + 1;
        if (j >= close || toks[j].tag != TOK_LPAREN) { ty_err(toks[key].line, "each case clause is a key and a body in parentheses."); break; }
        int body = ty_find(ty_body(toks, j, j + toks[j].span, 0, 0)); j += toks[j].span + 1;
        uint32_t tg = toks[key].as.sym; int p = s;
        if (tg != S_WILD) { p = ty[x].b; x = ty[x].c; }
        ty_print_count = 0;
        if (ty_meet(ty[body].a, ty_new(K_SCONS, p, rest, 0))) { char ps[TY_SHOW_MAX]; ty_show(ps, sizeof ps, p, 0);
            if (tg == S_WILD) ty_err(toks[key].line, "the '_ clause gets the tagged value, %s, but its body cannot take it: %s.", ps, ty_why);
            else ty_err(toks[key].line, "the clause for '%s gets its payload, %s, but its body cannot take it: %s.", sym_name(tg), ps, ty_why); }
        else if (ty_unify(ty[body].b, out)) ty_err(toks[key].line, "the clause for '%s does not leave what the other clauses leave: %s.", sym_name(tg), ty_why);
    }
}
/* `{(test) (branch) … (branch)} if`: each test leaves the stack as it was with an int on top, and the first that leaves a
   nonzero int runs the branch after it; the last branch runs when none does. */
static void ty_cond(Token *toks, int open, int close, int line) {
    ty_runs("if", line); int items = 0, s = ty_cur, out = ty_svar(); ty_cur = out;
    for (int j = open + 1; j < close; j += toks[j].span + 1, items++)
        if (toks[j].tag != TOK_LPAREN) { ty_err(toks[j].line, "`{...} if` holds only bodies: a test and its branch, in pairs, then the branch for when no test holds, as in {(dup 0 lt) (neg) (dup 9 gt) (drop 9) ()} if."); return; }
    if (items < 3 || items % 2 == 0) { ty_err(line, "`{...} if` takes tests and branches in pairs, then one last branch for when no test holds, but this one has %d bod%s. Write () for a branch that does nothing.", items, items == 1 ? "y" : "ies"); return; }
    for (int j = open + 1, k = 1; j < close; j += toks[j].span + 1, k++) {
        int body = ty_find(ty_body(toks, j, j + toks[j].span, 0, 0)), test = k % 2 && k < items; ty_print_count = 0;
        if (ty_meet(ty[body].a, s)) ty_err(toks[j].line, "%s %d of this `{...} if` cannot run on the stack below it: %s.", test ? "test" : "branch", (k + 1) / 2, ty_why);
        else if (test && ty_unify(ty[body].b, ty_new(K_SCONS, ty_new(K_INT, 0, 0, 0), s, 0))) ty_err(toks[j].line, "test %d of this `{...} if` must leave the stack as it was, with one int on top: %s.", (k + 1) / 2, ty_why);
        else if (!test && ty_unify(ty[body].b, out)) ty_err(toks[j].line, "branch %d of this `{...} if` does not leave what the others leave: %s.", (k + 1) / 2, ty_why);
    }
}
/* A literal's stack cells (K_SCONS), top first. Nothing between filling and
   reading it collects again. */
static int *ty_items, ty_items_cap;
/* A literal holds what its code leaves above the empty stack it starts on. A stack that ends in a
   variable instead comes from a call whose effect is not known yet, so the count of values is not known.
   The caller skips this after an error in the literal's code, which also leaves a variable. */
static int ty_lit_open(int out, int line) {
    if (ty[ty_tail(out)].kind == K_SNIL) return 0;
    ty_err(line, "the checker cannot count what this literal holds: its code ends in a call whose effect is not known yet (a recursive call or a body passed in), or in fail, which leaves any stack. Run the call before the literal and bind its result, as in `x f 'r let [r]`; write fail outside the literal.");
    return 1;
}
/* `[ins] [outs] effect` starts at token i. */
static int ty_sig_at(Token *toks, int i, int end) {
    if (i >= end || toks[i].tag != TOK_LBRACKET) return 0;
    int outs = i + toks[i].span + 1;
    return outs < end && toks[outs].tag == TOK_LBRACKET && outs + toks[outs].span + 1 < end && ty_word_is(&toks[outs + toks[outs].span + 1], "effect");
}
static void ty_range(Token *toks, int i, int end) {
    for (; i < end; i++) {
        Token *t = &toks[i]; int line = t->line; current_loc = LOC_PACK(t->fid, t->line, t->col);
        switch (t->tag) {
        case TOK_INT: ty_push(ty_new(K_INT, 0, 0, 0)); break;
        case TOK_FLOAT: ty_push(ty_new(K_FLOAT, 0, 0, 0)); break;
        case TOK_STRING: ty_push(ty_str(t->as.str.len)); break;
        case TOK_SYM: ty_push(ty_new(K_SYM, 0, 0, 0)); ty[ty_cur].sym = t->as.sym + 1; break;
        case TOK_LPAREN: {
            int close = i + t->span, nm = close + 1, sig_ins = 0, sig_outs = 0;
            /* runs in place, as eval_run decides: `(b) dip`, `(b) pthen`, `(t) (e) if`, `(p) (b) while` */
            int pair = close + 1 < end && toks[close+1].tag == TOK_LPAREN ? close + 1 + toks[close+1].span + 1 : -1;
            int inplace = (close + 1 < end && (ty_word_is(&toks[close+1], "dip") || ty_word_is(&toks[close+1], "pthen")))
                || (pair > 0 && pair < end && (ty_word_is(&toks[pair], "if") || ty_word_is(&toks[pair], "while")))
                || (close + 1 < end && i > 0 && toks[i-1].tag == TOK_RPAREN && (ty_word_is(&toks[close+1], "if") || ty_word_is(&toks[close+1], "while")));
            if (!inplace) { if (!ty_taint) ty_taint = line; ty_taint_new = 1; }
            if (ty_sig_at(toks, nm, end)) { sig_ins = nm; sig_outs = nm + toks[nm].span + 1; nm = sig_outs + toks[sig_outs].span + 2; }
            if (nm + 1 < end && toks[nm].tag == TOK_SYM && toks[nm+1].tag == TOK_WORD && toks[nm+1].as.sym == S_LET) {
                ty_define(toks, i, close, sig_ins, sig_outs, toks[nm].as.sym, line); i = nm + 1; break; }
            if (sig_ins) { ty_level++; int rmark, want = ty_rigid(ty_scheme(toks, sig_ins, sig_outs), &rmark), bt = ty_body(toks, i, close, ty[want].a, 0);
                if (ty_unify(want, bt)) ty_err(line, "this body does not have its declared type: %s.", ty_why);
                ty_unrigid(rmark); ty_level--; ty_occurs(-1, bt, ty_level); ty_push(bt); i = nm - 1; break; }
            ty_push(ty_body(toks, i, close, 0, 0)); i = close; break;
        }
        case TOK_LBRACKET: {
            int close = i + t->span;
            if (ty_sig_at(toks, i, end)) {
                /* `'name [ins] [outs] effect`: the word is declared before its body is written */
                int outs = close + 1, after = outs + toks[outs].span + 1;
                if (i == 0 || toks[i-1].tag != TOK_SYM) { ty_err(line, "a signature [ins] [outs] effect needs a body or a 'name right before its two lists."); i = after; break; }
                ty_pop(); ty_redefined(toks[i-1].as.sym, line, 0);
                tyb_push(toks[i-1].as.sym, ty_scheme(toks, i, outs), 1, line); tyb[tyb_n-1].declared = 1;
                ty_pending_add(ty_body_depth, 1);
                i = after; break;
            }
            if (close + 1 < end && ty_word_is(&toks[close+1], "effect")) { ty_err(line, "a signature is two lists of types, ins then outs, as in `(2 mul) [int] [int] effect`."); i = close + 1; break; }
            /* a list literal: its elements have one type. ty_body may move the pool, so ty is read after it returns. */
            int e0 = ty_errors, fn = ty_body(toks, i, close, 0, 1), out = ty[fn].b;
            if (ty_errors == e0 && ty_lit_open(out, line)) { ty_push(ty_var()); i = close; break; }
            int el = ty_var(), n = ty_depth(out); ty[el].prot = P_COPY;
            for (int s = ty_find(out), k = 0, hops = -ty_n; ty[s].kind == K_SCONS; s = ty_rest(s, &hops), k++)
                if (ty_need(ty[s].a)) { ty_err(line, "a list literal holds only values that can be copied: %s.", ty_why); break; }
                else if (ty_unify(el, ty[s].a)) { ty_err(line, "a list holds values of one type, but element %d from the end is not like the others: %s.", k + 1, ty_why); break; }
            ty_push(ty_list_of(el, n)); i = close; break;
        }
        case TOK_LBRACE: {
            int close = i + t->span;
            if (close + 1 < end && toks[close+1].tag == TOK_WORD && toks[close+1].as.sym == S_CASE) { ty_case(toks, i, close, line); i = close + 1; break; }
            if (close + 1 < end && toks[close+1].tag == TOK_WORD && toks[close+1].as.sym == S_IF) { ty_cond(toks, i, close, line); i = close + 1; break; }
            /* a {...} literal: a record, each value written after its 'key */
            int e0 = ty_errors, fn = ty_body(toks, i, close, 0, 1), out = ty[fn].b, n = 0;
            if (ty_errors == e0 && ty_lit_open(out, line)) { ty_push(ty_var()); i = close; break; }
            for (int s = ty_find(out), hops = -ty_n; ty[s].kind == K_SCONS; s = ty_rest(s, &hops)) {
                if (n >= ty_items_cap) { ty_items_cap = ty_items_cap ? 2*ty_items_cap : 1024; ty_items = realloc(ty_items, (size_t)ty_items_cap * sizeof(int)); if (!ty_items) die("type checker: out of memory for %d values", ty_items_cap); }
                ty_items[n++] = s; }
            for (int k = 0; k < n; k++) if (ty_need(ty[ty_items[k]].a)) { ty_err(line, "a record holds only values that can be copied: %s.", ty_why); break; }
            int rec = n % 2 == 0;
            for (int k = 1; rec && k < n; k += 2) if (ty[ty_find(ty[ty_items[k]].a)].kind != K_SYM) rec = 0;
            /* odd, with a symbol in every key place and a value that is not one: a record missing its last value */
            if (n % 2) { int keys = 1, vals = 0;
                for (int k = 0; k < n; k += 2) keys &= ty[ty_find(ty[ty_items[k]].a)].kind == K_SYM;
                for (int k = 1; k < n; k += 2) vals |= ty[ty_find(ty[ty_items[k]].a)].kind != K_SYM;
                int l = (int)ty[ty_items[0]].sym - 1;
                if (keys && vals && l >= 0) { ty_err(line, "record literal: key '%s has no value. Give it one, as in {'%s 0}.", sym_name(l), sym_name(l)); rec = -1; } }
            if (rec == 0) ty_err(line, "a {...} literal is a record, so each value follows its 'key, as in {'x 1 'y 2}. For code that pushes values, write a body: (1 2).");
            if (rec != 1) { ty_push(ty_var()); i = close; break; }
            { int row = ty_new(K_RNIL, 0, 0, 0);
                for (int k = n - 1; k >= 1; k -= 2) {
                    int l = (int)ty[ty_items[k]].sym - 1, twice = 0;
                    if (l < 0) { ty_err(line, "this {...} literal pairs each value with a symbol, so it is a record, but key %d is a symbol this literal computes. Write each key in the literal, as in {'name 1}.", (n - k) / 2 + 1); continue; }
                    ty[ty_items[k]].rigid = 1;
                    for (int m = 1; m < k; m += 2) if ((int)ty[ty_items[m]].sym - 1 == l) twice = 1;
                    if (twice) { ty_err(line, "this record literal has '%s twice.", sym_name(l)); continue; }
                    row = ty_new(K_REXT, ty_tag_label((uint32_t)l, 0), ty[ty_items[k-1]].a, row);
                }
                ty_push(ty_new(K_REC, row, 0, 0)); i = close; break; }
        }
        case TOK_WORD: {
            uint32_t w = t->as.sym; ty_at_word = sym_name(w);
            if (w == S_LET) {
                if (i == 0 || toks[i-1].tag != TOK_SYM) { ty_err(line, "let needs its name written before it, as in `42 'x let`."); break; }
                ty_pop(); int v = ty_pop();
                if (ty_need(v)) ty_err(line, "'%s' cannot be let-bound: %s. Keep it on the stack.", sym_name(toks[i-1].as.sym), ty_why);
                else if (ty_taint && ty_body_depth > 0 && ty_no_body(v))
                    ty_err(line, "'%s' is bound after the body on line %d, and it holds a body: %s. Bind it before that body is made, or in a word of its own.", sym_name(toks[i-1].as.sym), ty_taint, ty_why);
                ty_redefined(toks[i-1].as.sym, line, 0); tyb_push(toks[i-1].as.sym, v, 0, line); if (toks[i-2].tag == TOK_INT) tyb[tyb_n-1].lit = i - 1; break;
            }
            if (w == S_TAG) {
                if (i == 0 || toks[i-1].tag != TOK_SYM) { ty_err(line, "tag needs its tag written before it, as in `5 'n tag`."); break; }
                ty_pop(); int p = ty_pop(); uint32_t tg = toks[i-1].as.sym;
                if (tg == S_WILD) { ty_err(line, "'_ is the key of case's catch-all clause, so it cannot be a tag."); ty_push(ty_var()); }
                else ty_push(ty_new(K_TAG, ty_new(K_REXT, ty_tag_label(tg, ty_new(K_PRESENT, 0, 0, 0)), p, ty_new(K_RVAR, 0, 0, 0)), 0, 0));
                break;
            }
            if (w == S_CASE) { ty_err(line, "case needs its clauses written right before it, as in `x {'ok (…) 'no (…)} case`."); ty_pop(); ty_pop(); ty_push(ty_var()); break; }
            if (w == S_AT || w == S_INTO || w == S_EDIT) {
                /* the key is the symbol written right before the word */
                int kt = i - 1; int64_t ix;
                if (ty_int_at(toks, kt, &ix)) {
                    if (ix < 0 || ix >= LEN_ANY) { ty_err(line, "'%s' takes an index from 0 to %d, but this one is %lld.", sym_name(w), LEN_ANY - 1, (long long)ix); ty_cur = ty_svar(); break; }
                    /* the list proves it is long enough, so the element is there */
                    int v = ty_var(), s0 = ty_svar(), len = ty_len(LEN_ANY, (int)ix + 1), l = ty_new(K_LIST, v, len, 0), in, out; ty[v].prot = P_COPY;
                    if (w == S_AT) { in = ty_new(K_SCONS, l, s0, 0); out = ty_new(K_SCONS, v, s0, 0); }
                    else {
                        int below = ty_svar(); ty[below].sealed = 1;
                        int part = w == S_INTO ? v : ty_new(K_FN, ty_new(K_SCONS, v, below, 0), ty_new(K_SCONS, v, below, 0), 0);
                        out = ty_new(K_SCONS, l, s0, 0); in = ty_new(K_SCONS, part, out, 0); }
                    ty_apply(ty_new(K_FN, ty_new(K_SCONS, ty_new(K_INT, 0, 0, 0), in, 0), out, 0), sym_name(w), line, 0); break;
                }
                if (kt < 0 || toks[kt].tag != TOK_SYM) {
                    ty_err(line, "'%s' needs its key written right before it, as in `%s'name %s` for a record or `%s3 %s` for a list. For keys that are data, use a dict, `d key of`; for an index the program computes, use %s.", sym_name(w), w == S_EDIT ? "(1 plus) " : "", sym_name(w), w == S_EDIT ? "(1 plus) " : "", sym_name(w), w == S_AT ? "get" : "put");
                    ty_cur = ty_svar(); break;
                }
                if (w == S_INTO) {
                    /* into on a closed record without the key: the fix is the literal that builds the record */
                    int st = ty_find(ty_cur), rec = 0, row = 0;
                    for (int k = 0; k < 2 && ty[st].kind == K_SCONS; k++) st = ty_find(ty[st].b);
                    if (ty[st].kind == K_SCONS && ty[rec = ty_find(ty[st].a)].kind == K_REC)
                        for (row = ty_find(ty[rec].a); ty[row].kind == K_REXT && ty[ty[row].a].sym != toks[kt].as.sym; row = ty_find(ty[row].c)) {}
                    if (row && ty[row].kind == K_RNIL) {
                        char rs[TY_SHOW_MAX], ex[64] = "…"; Token *vt = kt > 0 ? &toks[kt-1] : 0; ty_print_count = 0; ty_show(rs, sizeof rs, rec, 0);
                        if (vt && vt->tag == TOK_INT) snprintf(ex, sizeof ex, "%lld", (long long)vt->as.i);
                        else if (vt && vt->tag == TOK_FLOAT) float_text(ex, sizeof ex, vt->as.f);
                        else if (vt && vt->tag == TOK_WORD && tyb_find(vt->as.sym) >= 0 && !tyb[tyb_find(vt->as.sym)].word) snprintf(ex, sizeof ex, "%s", sym_name(vt->as.sym));
                        else if (vt && vt->tag == TOK_SYM) snprintf(ex, sizeof ex, "'%s", sym_name(vt->as.sym));
                        const char *k = sym_name(toks[kt].as.sym);
                        ty_err(line, "into replaces the value of a key the record has, but this record, %s, has no '%s. A record has the keys its literal names: build it with '%s, as in {'%s %s}.", rs, k, k, k, ex);
                        ty_pop(); ty_pop(); break;
                    }
                }
                int key = ty_tag_label(toks[kt].as.sym, 0), s0 = ty_svar(), r = ty_new(K_RVAR, 0, 0, 0), v = ty_var(), in, out;
                ty[v].prot = P_COPY;
                int sym = ty_new(K_SYM, 0, 0, 0);
                if (w == S_AT) {
                    in = ty_new(K_SCONS, sym, ty_new(K_SCONS, ty_new(K_REC, ty_new(K_REXT, key, v, r), 0, 0), s0, 0), 0);
                    out = ty_new(K_SCONS, v, s0, 0);
                } else if (w == S_INTO) {
                    int old = ty_new(K_REC, ty_new(K_REXT, key, ty_var(), r), 0, 0);
                    in = ty_new(K_SCONS, sym, ty_new(K_SCONS, v, ty_new(K_SCONS, old, s0, 0), 0), 0);
                    out = ty_new(K_SCONS, ty_new(K_REC, ty_new(K_REXT, key, v, r), 0, 0), s0, 0);
                } else {
                    int u = ty_var(), below = ty_svar(); ty[below].sealed = 1; ty[u].prot = P_COPY;
                    int body = ty_new(K_FN, ty_new(K_SCONS, v, below, 0), ty_new(K_SCONS, u, below, 0), 0);
                    in = ty_new(K_SCONS, sym, ty_new(K_SCONS, body, ty_new(K_SCONS, ty_new(K_REC, ty_new(K_REXT, key, v, r), 0, 0), s0, 0), 0), 0);
                    out = ty_new(K_SCONS, ty_new(K_REC, ty_new(K_REXT, key, u, r), 0, 0), s0, 0);
                }
                ty_apply(ty_new(K_FN, in, out, 0), sym_name(w), line, 0); break;
            }
            if (w == S_LONG) {
                /* `xs 3 long`: xs 'ok when it holds at least 3 elements, else xs 'no */
                int64_t n;
                if (!ty_int_at(toks, i - 1, &n) || n < 0 || n >= LEN_ANY) { ty_err(line, "long needs the fewest elements the list may hold written right before it, as in `xs 3 long`."); ty_cur = ty_svar(); break; }
                int el = ty_var(), s0 = ty_svar(), has = ty_list_of(el, (int)n), not = ty_list_of(el, 0), st = ty_find(ty_cur); ty[el].prot = P_COPY;
                if (ty[st].kind == K_SCONS && ty[st = ty_find(ty[st].b)].kind == K_SCONS) ty[has].sym = ty[not].sym = ty[st = ty_find(ty[st].a)].kind == K_LIST ? ty[st].sym : 0;
                int row = ty_new(K_REXT, ty_tag_label(S_NO, ty_new(K_PRESENT, 0, 0, 0)), not, ty_new(K_RNIL, 0, 0, 0));
                row = ty_new(K_REXT, ty_tag_label(S_OK, ty_new(K_PRESENT, 0, 0, 0)), has, row);
                int in = ty_new(K_SCONS, ty_new(K_INT, 0, 0, 0), ty_new(K_SCONS, ty_list_of(el, LEN_ANY), s0, 0), 0);
                ty_apply(ty_new(K_FN, in, ty_new(K_SCONS, ty_new(K_TAG, row, 0, 0), s0, 0), 0), "long", line, 0); break;
            }
            if (w == S_ON) {
                int top = ty_find(ty_cur), l = ty[top].kind == K_SCONS ? (int)ty[top].sym - 1 : -1; ty_pop(); int h = ty_pop();
                if (l < 0) { ty_err(line, "on needs its event written right before it, as in `(…) 'tick on`."); break; }
                const char *en = sym_name(l);
                if (strcmp(en, "tick") && strcmp(en, "keydown") && strcmp(en, "keyup") && strcmp(en, "text") && strcmp(en, "mousedown") && strcmp(en, "mouseup") && strcmp(en, "mousemove") && strcmp(en, "resize")) {
                    ty_err(line, "on has no event '%s. The events are 'tick 'keydown 'keyup 'text 'mousedown 'mouseup 'mousemove 'resize.", en); break; }
                if (ty_unify(ty_new(K_FN, ty_svar(), ty_svar(), 0), h)) { ty_err(line, "on takes a body as its handler: %s.", ty_why); break; }
                if (ty_body_depth) { ty_err(line, "on registers a handler for the whole program, so it runs at the top level, not inside a body."); break; }
                if (ty_shown) { ty_err(line, "this handler is registered after show starts the event loop, so it never runs. Register it before show."); break; }
                if (ty_on_n == MAX_HANDLERS) die("type checker: expected at most %d 'on' handlers, received one more. Merge the handlers for one event into one body.", MAX_HANDLERS);
                ty_on[ty_on_n] = h; ty_on_line[ty_on_n] = line; ty_on_kind[ty_on_n++] = !strcmp(en, "text") ? 3 : !strcmp(en, "resize") ? 2 : strncmp(en, "mouse", 5) == 0; break;
            }
            if (w == S_SHOW) {
                /* Every handler and render run on the stack below show: a handler takes the event's ints,
                   or 'text's str, and leaves the stack as it found it; render takes a copy of the top value.
                   show never returns. */
                if (ty_body_depth) ty_err(line, "show starts the event loop and never returns, so it runs at the top level, after every handler.");
                ty_runs("show", line); ty_shown = 1;
                int render = ty_pop(), below = ty_cur, top = ty_pop(); ty_cur = below;
                for (int x = ty_find(below), hops = -ty_n; ty[x].kind == K_SCONS; x = ty_rest(x, &hops))
                    if (ty_need(ty[x].a)) { ty_err(line, "show ends the program when its window closes, so a value it leaves on the stack is never freed: %s.", ty_why); break; }
                for (int k = 0; k < ty_on_n; k++) {
                    int ev = ty_on_kind[k] == 3 ? ty_str(0) : ty_new(K_INT, 0, 0, 0);
                    int in = ty_new(K_SCONS, ev, below, 0);
                    if (ty_on_kind[k] == 1 || ty_on_kind[k] == 2) in = ty_new(K_SCONS, ty_new(K_INT, 0, 0, 0), in, 0);
                    int h = ty_find(ty_on[k]);
                    if (ty_meet(ty[h].a, in) || ty_meet(ty[h].b, below)) ty_err(ty_on_line[k], "this handler must take the event's %s and leave the stack below show as it was: %s.", ty_on_kind[k] == 3 ? "str" : ty_on_kind[k] == 2 ? "w and h" : ty_on_kind[k] ? "x and y" : "int", ty_why);
                }
                int bad = ty_unify(render, ty_new(K_FN, ty_svar(), ty_svar(), 0)); render = ty_find(render);
                if (bad || ty_meet(ty[render].a, ty_new(K_SCONS, top, below, 0)) || ty_meet(ty[render].b, below)) ty_err(line, "show's render body takes a copy of the top value and leaves the stack as it was: %s.", ty_why);
                ty_cur = ty_svar(); break;
            }
            /* A field may hold a result for must to unwrap; anything else on top means must was written for at or edit. */
            if (w == S_MUST && i > 0 && toks[i-1].tag == TOK_WORD && (toks[i-1].as.sym == S_AT || toks[i-1].as.sym == S_EDIT)) {
                int st = ty_find(ty_cur);
                int no = ty_new(K_REXT, ty_tag_label(S_NO, ty_new(K_PRESENT, 0, 0, 0)), ty_var(), ty_new(K_RNIL, 0, 0, 0)), res = ty_new(K_TAG, ty_new(K_REXT, ty_tag_label(S_OK, ty_new(K_PRESENT, 0, 0, 0)), ty_var(), no), 0, 0);
                if (ty[st].kind == K_SCONS && ty_unify(res, ty[st].a)) {
                    ty_err(line, "%s never fails: the checker proves the part is there, so it gives %s, and %s. Drop must.", sym_name(toks[i-1].as.sym), toks[i-1].as.sym == S_AT ? "the value" : "the whole", ty_why);
                    break; } }
            int b = tyb_find(w);
            if (b >= 0) {
                if (tyb[b].word == 2) {
                    if (ty_rec_n == ty_rec_cap) { ty_rec_cap = ty_rec_cap ? 2*ty_rec_cap : 256;
                        ty_rec = realloc(ty_rec, (size_t)ty_rec_cap * sizeof *ty_rec);
                        if (!ty_rec) die("type checker: out of memory for %d recursive calls", ty_rec_cap); }
                    int level = ty_level; ty_level = tyb[b].ty;
                    int fn = ty_new(K_FN, ty_svar(), ty_svar(), 0);
                    ty_level = level;
                    ty_rec[ty_rec_n].call = fn; ty_rec[ty_rec_n].line = line; ty_rec[ty_rec_n++].owner = b;
                    ty_apply(fn, sym_name(w), line, 1); }
                else if (tyb[b].word) ty_apply(tyb[b].ty, sym_name(w), line, b >= tyb_prelude); else {
                    int v = ty_use(tyb[b].ty); ty_push(v); if (ty[v].kind == K_LIST || ty[v].kind == K_VAR) toks[i].borrow = ty_borrows(toks, i, end); }
                break;
            }
            if (ty_builtin[w]) { ty_apply(ty_builtin[w], sym_name(w), line, 0);
                /* `0 9 range` holds 9 ints */
                int64_t from, to; if (w == S_RANGE && ty_int_at(toks, i - 2, &from) && ty_int_at(toks, i - 1, &to) && from >= 0 && to > from && to < LEN_ANY) { ty_pop(); ty_push(ty_list_of(ty_new(K_INT, 0, 0, 0), (int)(to - from))); }
                break; }
            { int later = 0, word = 0;
              for (int j = i + 1; j + 1 < ty_tok_end && !later; j++) if (toks[j].tag == TOK_SYM && toks[j].as.sym == w && toks[j+1].tag == TOK_WORD && toks[j+1].as.sym == S_LET) later = toks[j].line, word = toks[j-1].tag == TOK_RPAREN || ty_word_is(&toks[j-1], "effect");
              if (later && !word) ty_err(line, "unknown word '%s': it is bound later, on line %d. Bind it before this use.", sym_name(w), later);
              else if (later) ty_err(line, "unknown word '%s': it is defined later, on line %d. A word used before its definition needs `'%s [ins] [outs] effect` before its first use.", sym_name(w), later, sym_name(w));
              else { const char *libs = lib_defining(sym_name(w));
                  if (*libs) ty_err(line, "unknown word '%s': %s defines it; cat that file before the file that uses it.", sym_name(w), libs);
                  else ty_err(line, "unknown word '%s'.", sym_name(w)); } }
            break;
        }
        default: break;
        }
    }
}
/* What a list, dict, box or record holds is copyable, in the table and in signatures alike. */
/* The walk collects what the containers hold, then marks it: marking walks terms too (ty_need), with the
   same work stack and stamps. */
static int *ty_held, ty_held_cap;
static void ty_held_push(int *h, int t) {
    if (*h == ty_held_cap) { ty_held_cap = ty_held_cap ? 2*ty_held_cap : 256; ty_held = realloc(ty_held, (size_t)ty_held_cap * sizeof(int)); if (!ty_held) die("type checker: out of memory for %d held types", ty_held_cap); }
    ty_held[(*h)++] = t;
}
static void ty_held_copy(int t, Token *tok) {
    int n = 0, h = 0, stamp = ++ty_stamp; ty_work_push(&n, t);
    while (n) {
        int x = ty_find(ty_work[--n]);
        if (ty_mark[x] == stamp) continue;
        ty_mark[x] = stamp;
        if (ty[x].kind == K_LIST || ty[x].kind == K_DICT || ty[x].kind == K_BOX) ty_held_push(&h, ty_find(ty[x].a));
        /* a record's fields are held; a tagged type's payloads are not, though both are rows */
        else if (ty[x].kind == K_REC)
            for (int r = ty_find(ty[x].a), hops = -ty_n; ty[r].kind == K_REXT; r = ty_rest(r, &hops)) ty_held_push(&h, ty_find(ty[r].b));
        if (!ty_isvar(ty[x].kind)) ty_work_parts(&n, x);
    }
    for (int k = 0; k < h; k++) ty_mark_copy(ty_held[k], tok);
}
/* The builtin table: 'name [ins] [outs]. */
static void ty_read_table(Token *toks, int n) {
    ty_in_table = 1;
    for (int i = 0; i + 1 < n; ) {
        int outs = i + 1 < n && toks[i+1].tag == TOK_LBRACKET ? i + 2 + toks[i+1].span : n;
        if (toks[i].tag != TOK_SYM || outs >= n || toks[outs].tag != TOK_LBRACKET) die("type table: expected 'name [ins] [outs] at line %d", toks[i].line);
        TyNames nm = {0};
        ty_level++; int t = ty_fn_lists(toks, i + 1, outs, &nm, 0, 0, 0);
        /* What a primitive's type asks to be copyable: an input it drops or duplicates (it appears a different
           number of times among the outputs, at the top level) and anything a list, dict, box or record holds. */
        for (int x = ty_find(ty[t].a), hx = -ty_n; ty[x].kind == K_SCONS; x = ty_rest(x, &hx)) {
            int v = ty_find(ty[x].a), in = 0, out = 0;
            if (ty[v].kind != K_VAR) continue;
            for (int y = ty_find(ty[t].a), hy = -ty_n; ty[y].kind == K_SCONS; y = ty_rest(y, &hy)) in += ty_find(ty[y].a) == v;
            for (int y = ty_find(ty[t].b), hy = -ty_n; ty[y].kind == K_SCONS; y = ty_rest(y, &hy)) out += ty_find(ty[y].a) == v;
            if (in != out) ty[v].prot |= P_COPY;
        }
        ty_held_copy(t, &toks[i]);
        ty_level--; ty_rows_apart(t, &nm, &toks[i]);
        ty_generalize(t); ty_builtin[toks[i].as.sym] = t; i = outs + toks[outs].span + 1;
    }
    ty_in_table = 0;
}
/* The shell keeps values on the stack between lines, so its program may end on a box. */
static int ty_shell;
static int infer_program(Token *table, int table_n, Token *toks, int count, int user_start) {
    /* Each call starts clean: the shell checks every line again with the lines before it. */
    ty_n = 1; ty_level = 0; ty_links_n = 0; ty_memo_n = 0; ty_rigid_n = 0; tyi_n = 0; ty_defining = 0; ty_rec_n = 0;
    tyb_n = 0; tyb_prelude = 0; ty_body_depth = 0; ty_runs_floor = 0; ty_in_prelude = 0;
    ty_errors = 0; ty_on_n = 0; ty_shown = 0; ty_rigid_rest = 0; ty_depth_why = 0; ty_print_count = 0; ty_taint = 0; ty_taint_new = 0;
    memset(ty_builtin, 0, sizeof ty_builtin); ty_tag_pairs_n = 0; ty_row_tag = 0; ty_asking = 0;
    if (ty_pending) memset(ty_pending, 0, (size_t)ty_pending_cap * sizeof *ty_pending);
    ty_read_table(table, table_n);
    ty_cur = ty_new(K_SNIL, 0, 0, 0);
    ty_tok_end = count;
    ty_in_prelude = 1; ty_range(toks, 0, user_start); ty_in_prelude = 0; tyb_prelude = tyb_n;
    ty_cur = ty_new(K_SNIL, 0, 0, 0);
    ty_range(toks, user_start, count);
    ty_undefined(tyb_prelude);
    /* after an error the stack's types may be made up, so the end is checked only when nothing failed */
    for (int x = ty_find(ty_cur), hops = -ty_n; !ty_errors && !ty_shell && ty[x].kind == K_SCONS; x = ty_rest(x, &hops))
        if (ty_need(ty[x].a)) { ty_err(LOC_LINE(current_loc), "the program ends with a value left on the stack that is never freed: %s.", ty_why); break; }
    return ty_errors;
}
/* ---- PRIMITIVES ---- */
/* The aux stack holds what must step aside while code runs: bodies being
   executed, dip's saved value, case's clauses, each/fold's input. It never
   moves, so a body executes in place from it. eval_run releases whatever a
   primitive staged there when that primitive returns. */
static Value aux[STACK_MAX];
static int asp = 0;
static Value *aux_reserve(int n) {
    if (asp + n > STACK_MAX) die("aux stack overflow: %d of %d slots in use, %d more needed. It holds the bodies and values of every primitive still running, so deep nesting of dip/each/fold/case over large values fills it.", asp, STACK_MAX, n);
    Value *p = &aux[asp]; asp += n; return p;
}
static Value *aux_take(int n) {
    Value *p = aux_reserve(n); VCPY(p, &stack[sp-n], n); sp -= n; return p;
}
/* A list of numbers on top, still in slots, becomes one packed slot; any other list stays as it is. */
static void pack_top(void) {
    Value h = stack[sp-1]; int n = (int)h.as.compound.len; if (h.tag != VAL_LIST || !n) return;
    Value *e = &stack[sp-1-n]; PackKind kind = PK_BYTE;
    if (e[n-1].tag == VAL_FLOAT) kind = PK_FLOAT; else if (e[n-1].tag != VAL_INT) return;
    for (int i = 0; kind == PK_BYTE && i < n; i++) if ((uint64_t)e[i].as.i > 255) kind = PK_INT;
    Pack *p = pack_alloc(kind, n); p->len = n;
    if (kind == PK_BYTE) for (int i = 0; i < n; i++) PACK_B(p)[i] = (unsigned char)e[i].as.i;
    else if (kind == PK_INT) for (int i = 0; i < n; i++) p->w[i] = e[i].as.i;
    else for (int i = 0; i < n; i++) PACK_F(p)[i] = e[i].as.f;
    sp -= n; stack[sp-1] = pack_value(p);
}
/* Element i of a list a primitive staged on aux, pushed. h is its header; st is from elem_starts. */
static inline void push_elem(Value h, const Value *list, const int *st, int i) {
    if (h.tag == VAL_PACK) spush(pack_get(PACK(h), i));
    else if (st) SPUSH(&list[st[i]], st[i+1]-st[i]); else spush(list[i]);
}
static int list_len(Value h) { return h.tag == VAL_PACK ? PACK(h)->len : (int)h.as.compound.len; }
/* st[i] is where element i starts; st[len] is the header slot. */
static void fill_starts(int *st, const Value *data, int slots, int len) {
    st[len] = slots-1; for (int i = len-1; i >= 0; i--) st[i] = st[i+1] - val_slots(data[st[i+1]-1]);
}
/* Element starts of a compound, staged on aux; NULL when every element is one slot. */
static int *elem_starts(Value *data, int slots, int len) {
    if (slots == len + 1 || data[slots-1].tag == VAL_PACK) return NULL;
    int *st = (int*)aux_reserve((int)(((size_t)(len+1)*sizeof(int)+sizeof(Value)-1)/sizeof(Value)));
    fill_starts(st, data, slots, len);
    return st;
}
#define POP_VAL(name) \
    Value name##_top = stack[sp-1]; int name##_s = val_slots(name##_top); Value *name##_buf = aux_take(name##_s)
/* The bodies a running primitive took, by aux index of their header: eval_run frees them when the
   primitive returns. */
static int *staged, staged_n, staged_cap;
static inline void stage_body(int at) {
    if (staged_n == staged_cap) { staged_cap = staged_cap ? 2*staged_cap : 256; staged = realloc(staged, (size_t)staged_cap*sizeof(int)); if (!staged) die("out of memory: %d staged bodies", staged_cap); }
    staged[staged_n++] = at;
}
#define POP_BODY(name) POP_VAL(name); stage_body(asp-1)
static void deep_copy_values(Value *dst, const Value *src, int slots);
static void prim_dup(Frame *e) { (void)e; Value top=stack[sp-1]; if(top.tag<=VAL_XT){spush(top);return;} int s=val_slots(top); stack_room(s,"dup"); deep_copy_values(&stack[sp],&stack[sp-s],s); sp+=s; }
static void prim_drop(Frame *e) { (void)e; Value top=stack[sp-1]; if(top.tag<=VAL_XT){sp--;return;} int s=val_slots(top); deep_free_values(&stack[sp-s],s); sp-=s; }
static void slot_reverse(Value *a,int n){for(int i=0,j=n-1;i<j;i++,j--){Value t=a[i];a[i]=a[j];a[j]=t;}}
/* Exchange the adjacent runs [base, base+n1) and [base+n1, base+n1+n2): the shorter run waits on the
   aux stack while one memmove shifts the longer. With no room on the aux stack, three reversals do the
   same in place, more slowly. */
static void swap_blocks(int base,int n1,int n2){
    int a0=asp;
    if(asp+(n1<n2?n1:n2)>STACK_MAX){ slot_reverse(&stack[base],n1+n2); slot_reverse(&stack[base],n2); slot_reverse(&stack[base+n2],n1); return; }
    if(n1<=n2){ Value *t=aux_reserve(n1); VCPY(t,&stack[base],n1); memmove(&stack[base],&stack[base+n1],(size_t)n2*sizeof(Value)); VCPY(&stack[base+n2],t,n1); }
    else { Value *t=aux_reserve(n2); VCPY(t,&stack[base+n1],n2); memmove(&stack[base+n2],&stack[base],(size_t)n1*sizeof(Value)); VCPY(&stack[base],t,n2); }
    asp=a0;
}
/* Where the value ending at slot `end` starts. */
static int val_start(int end) {
    return end - val_slots(stack[end-1]);
}
static void prim_swap(Frame *e) {
    (void)e;
    if(sp>=2&&stack[sp-1].tag<=VAL_XT&&stack[sp-2].tag<=VAL_XT){Value t=stack[sp-1];stack[sp-1]=stack[sp-2];stack[sp-2]=t;return;}
    int b=val_start(sp),a=val_start(b); swap_blocks(a,b-a,sp-b);
}
static void prim_over(Frame *e) {
    (void)e;
    if(sp>=2&&sp<STACK_MAX&&stack[sp-1].tag<=VAL_XT&&stack[sp-2].tag<=VAL_XT){stack[sp]=stack[sp-2];sp++;return;}
    int b=val_start(sp),a=val_start(b);
    stack_room(b-a,"over");
    deep_copy_values(&stack[sp],&stack[a],b-a); sp+=b-a;
}
static void prim_dip(Frame *env) {
    POP_BODY(body);
    POP_VAL(saved); eval_body(body_buf,body_s,env);
    SPUSH(saved_buf,saved_s);
}
/* `(body) dip` written in place. Keep it noinline: inlined, it makes clang lay out eval_run's hot
   loop worse, and zoom.slap slows. */
__attribute__((noinline)) static void dip_run(Value *body, int slots, Frame *ee) { POP_VAL(saved); eval_in(body,slots,ee); SPUSH(saved_buf,saved_s); }
static void prim_apply(Frame *env) { POP_BODY(body); eval_body(body_buf,body_s,env); }
/* Integer plus/sub/mul wrap at 64 bits: computed in uint64_t, where overflow is defined. */
#define ARITH2(nm,iop,fop) static void prim_##nm(Frame *e){(void)e;Value b=spop(),a=spop(); \
    if(a.tag==VAL_INT&&b.tag==VAL_INT) spush(val_int((int64_t)((uint64_t)a.as.i iop (uint64_t)b.as.i))); \
    else spush(val_float(a.as.f fop b.as.f));}
ARITH2(plus,+,+) ARITH2(sub,-,-) ARITH2(mul,*,*)
static void int_div_check(const char *who,int64_t a,int64_t b){
    if(b==0) die("%s: division by zero",who);
    if(a==INT64_MIN&&b==-1) die("%s: %lld / -1 overflows a 64-bit int",who,(long long)a);
}
static void prim_div(Frame *e) { (void)e; Value b=spop(),a=spop();
    if(a.tag==VAL_INT&&b.tag==VAL_INT){int_div_check("div",a.as.i,b.as.i);spush(val_int(a.as.i/b.as.i));}
    else spush(val_float(a.as.f/b.as.f)); }
static void prim_mod(Frame *e){(void)e;int64_t b=pop_int(),a=pop_int();int_div_check("mod",a,b);spush(val_int(a%b));}
#define INTOP2(nm,expr) static void prim_##nm(Frame *e){(void)e;int64_t b=pop_int(),a=pop_int();spush(val_int(expr));}
#define SHIFT_OK(nm) (b<0||b>63?(die(#nm ": shift count %lld is outside 0-63",(long long)b),0):1)
INTOP2(band,a&b) INTOP2(bor,a|b) INTOP2(bxor,a^b) INTOP2(shl,SHIFT_OK(shl)?(int64_t)((uint64_t)a<<b):0) INTOP2(shr,SHIFT_OK(shr)?(int64_t)((uint64_t)a>>b):0)
/* An int under a one-slot int is a whole int, because a compound ends in its header. */
#define CMP2(nm,iop,expr) static void prim_##nm(Frame *e){(void)e; if(stack[sp-1].tag==VAL_INT&&stack[sp-2].tag==VAL_INT){ sp--; stack[sp-1]=val_int(stack[sp-1].as.i iop stack[sp].as.i); return; } int b=val_start(sp),a=val_start(b),r=(expr);deep_free_values(&stack[a],sp-a);sp=a;spush(val_int(r?1:0));}
CMP2(eq, ==, val_equal(&stack[a],b-a,&stack[b],sp-b))
CMP2(lt, <, stack[b-1].tag==VAL_INT ? stack[b-1].as.i<stack[sp-1].as.i : stack[b-1].as.f<stack[sp-1].as.f)
static void prim_print(Frame *e){(void)e;Value top=stack[sp-1];int s=val_slots(top);val_print(&stack[sp-s],s,stdout);printf("\n");deep_free_values(&stack[sp-s],s);sp-=s;
    if(ferror(stdout)) die("print: cannot write to stdout: %s", strerror(errno));}
/* A failed write to stdout must not exit 0. */
static void stdout_check(void){ if(fflush(stdout)||ferror(stdout)){ fprintf(stderr,"slap: cannot write to stdout: %s\n",strerror(errno)); _exit(1); } }
/* splitmix64 (Steele, Lea & Flood 2014): 64-bit output, where rand() stops at RAND_MAX. */
static uint64_t rng_state;
static uint64_t rng_next(void){ uint64_t z=(rng_state+=0x9E3779B97F4A7C15ull); z=(z^(z>>30))*0xBF58476D1CE4E5B9ull; z=(z^(z>>27))*0x94D049BB133111EBull; return z^(z>>31); }
static void prim_random(Frame *e){(void)e;int64_t max=pop_int();if(max<1)die("random: max must be at least 1, got %lld",(long long)max);
    uint64_t m=(uint64_t)max,lim=UINT64_MAX-UINT64_MAX%m,r; do r=rng_next(); while(r>=lim); spush(val_int((int64_t)(r%m)));}
static void push_ok(void) { spush(val_compound(VAL_TAGGED,S_OK,val_slots(stack[sp-1])+1)); }
static void push_no(void) { spush(val_compound(VAL_TAGGED,S_NO,val_slots(stack[sp-1])+1)); }
static void push_none(void) { spush(val_compound(VAL_TUPLE,0,1)); spush(val_compound(VAL_TAGGED,S_NO,2)); }
/* The clauses of `{...} if`: tests and branches by turns, then the last branch. */
static int **body_starts;
static void cond_run(Value *c, int n, Frame *env) {
    int len=(int)c[n-1].as.compound.len,*st=body_starts[c[n-1].flags>>8],k=0;
    for(;k+1<len;k+=2){ int b=st?st[k]:k; eval_in(&c[b],(st?st[k+1]:k+1)-b,env); if(pop_int()){ k++; break; } }
    int b=st?st[k]:k; eval_in(&c[b],(st?st[k+1]:k+1)-b,env);
}
static void prim_if(Frame *env) {
    if(speek().flags&VF_COND){ POP_BODY(clauses); cond_run(clauses_buf,clauses_s,env); return; }
    POP_BODY(el); POP_BODY(then);
    Value cond=spop();
    if(cond.as.i) eval_body(then_buf,then_s,env); else eval_body(el_buf,el_s,env);
}
/* The clause list is a record literal, built when the program is read; its bodies are code at the case,
   so they run in the frame that runs case. A clause runs on its tag's payload, already in place under the
   tagged value's header; '_ runs on the tagged value. */
static void case_run(Value *clauses, int n, Frame *env) {
    int len=(int)clauses[n-1].as.compound.len; uint32_t tag_sym=stack[sp-1].as.compound.len;
    ElemRef br = record_field(clauses,n,len,tag_sym);
    if (br.base >= 0) sp--; else br = record_field(clauses,n,len,S_WILD);
    eval_in(&clauses[br.base],br.slots,env);
}
static void prim_case(Frame *env) { POP_VAL(clauses); stage_body(asp-1); case_run(clauses_buf,clauses_s,env); }
static void prim_tag(Frame *e) {
    (void)e;
    uint32_t tag_sym=pop_sym();
    Value payload_top=stack[sp-1];
    int payload_s=val_slots(payload_top);
    spush(val_compound(VAL_TAGGED,tag_sym,payload_s+1));
}
static void prim_must(Frame *e) {
    (void)e; Value top=speek();
    if(top.as.compound.len==S_OK) { sp--; return; }
    die("must: expected 'ok tagged, got '%s tagged (its payload is on top of the stack below)", sym_name(top.as.compound.len));
}
/* tagged default (body) pthen: on 'ok run body on the payload in env, else leave default under the tagged,
   re-tagged 'no. */
static void pthen_run(Value *body, int n, Frame *env) {
    POP_VAL(def);
    Value top=stack[sp-1];
    if(top.as.compound.len==S_OK){ deep_free_values(def_buf,def_s); sp--; eval_in(body,n,env); return; }
    stack[sp-1].as.compound.len=S_NO;
    int ts=val_slots(top); SPUSH(def_buf,def_s); swap_blocks(sp-def_s-ts,ts,def_s);
}
static void prim_pthen(Frame *env) { POP_BODY(body); Frame *f=body_buf[body_s-1].as.compound.env; pthen_run(body_buf,body_s,f?f:env); }
static void prim_while(Frame *env) {
    POP_BODY(body); POP_BODY(pred);
    for(;;){eval_body(pred_buf,pred_s,env);if(!pop_int())break;eval_body(body_buf,body_s,env);}
}
static void prim_itof(Frame *e){(void)e;spush(val_float((double)pop_int()));}
static void prim_ftoi(Frame *e){(void)e;double f=pop_float();
    if(!(f>=-9223372036854775808.0&&f<9223372036854775808.0)) die("ftoi: %g does not fit in an int",f);
    spush(val_int((int64_t)f));}
static void prim_float_bits(Frame *e){(void)e;double f=pop_float();int64_t b;memcpy(&b,&f,8);spush(val_int(b));}
static void prim_bits_float(Frame *e){(void)e;int64_t b=pop_int();double f;memcpy(&f,&b,8);spush(val_float(f));}
#define FLOAT1(nm,fn) static void prim_##nm(Frame *e){(void)e;spush(val_float(fn(pop_float())));}
FLOAT1(fsqrt,sqrt)
FLOAT1(ffloor,floor) FLOAT1(fround,round) FLOAT1(fexp,exp) FLOAT1(flog,log)
#define FLOAT2(nm,fn) static void prim_##nm(Frame *e){(void)e;double b=pop_float(),a=pop_float();spush(val_float(fn(a,b)));}
FLOAT2(fpow,pow) FLOAT2(fatan2,atan2)
static void dict_data_free(DictData *dd);
static void prim_size(Frame *e) {
    (void)e; Value top=speek();
    if(top.tag==VAL_PACK){ int n=PACK(top)->len; pack_drop(PACK(top)); stack[sp-1]=val_int(n); return; }
    int s=val_slots(top); deep_free_values(&stack[sp-s],s); sp-=s; spush(val_int((int)top.as.compound.len));
}
static void prim_push_op(Frame *e) {
    (void)e; int vb=val_start(sp),vs=sp-vb;
    Value h=stack[vb-1];
    if(h.tag==VAL_PACK||(h.as.compound.len==0&&vs==1&&(stack[sp-1].tag==VAL_INT||stack[sp-1].tag==VAL_FLOAT))){
        Value v=stack[sp-1]; Pack *p=h.tag==VAL_PACK?pack_room(&stack[sp-2],(int64_t)PACK(h)->len+1):pack_alloc(v.tag==VAL_FLOAT?PK_FLOAT:PK_BYTE,16);
        p=pack_put(p,p->len,v); p->len++; sp--; stack[sp-1]=pack_value(p); return;
    }
    memmove(&stack[vb-1],&stack[vb],(size_t)vs*sizeof(Value));
    h.as.compound.len++; h.as.compound.slots+=(uint32_t)vs; h.loc=0; stack[sp-1]=h;
}
#define MUST_PAIR(nm) static void prim_##nm(Frame *e) { prim_##nm##_impl(e,1); } \
    static void prim_##nm##_must(Frame *e) { prim_##nm##_impl(e,0); }
static inline void prim_pop_impl(Frame *e, int tagged) {
    (void)e; Value top=speek();
    if(top.tag==VAL_PACK){ Pack *p=PACK(top); int n=p->len;
        if(n==0) { if(tagged) push_none(); else die("pop: empty list"); return; }
        Value v=pack_get(p,n-1);
        if(p->refs>1){ p->refs--; p=pack_slice(p,0,n-1,n-1); stack[sp-1]=pack_value(p); } else p->len--;
        spush(v); if(tagged) push_ok(); return; }
    int s=val_slots(top),len=(int)top.as.compound.len,base=sp-s;
    if(len==0) { if(tagged) push_none(); else die("pop: empty list"); return; }
    ElemRef last=compound_elem(&stack[base],s,len,len-1);
    memmove(&stack[base+last.base+1],&stack[base+last.base],(size_t)last.slots*sizeof(Value));
    top.as.compound.len--; top.as.compound.slots-=(uint32_t)last.slots; top.loc=0; stack[base+last.base]=top;
    if(tagged) push_ok();
}
MUST_PAIR(pop)
static inline void prim_long_impl(Frame *e, int tagged) {
    (void)e; int64_t need=pop_int(); int len=list_len(speek());
    if(len>=need) { if(tagged) push_ok(); } else if(tagged) spush(val_compound(VAL_TAGGED,S_NO,val_slots(stack[sp-1])+1)); else die("long: expected at least %lld element%s, the list has %d",(long long)need,need==1?"":"s",len);
}
MUST_PAIR(long)
static inline void prim_get_impl(Frame *e, int tagged) {
    (void)e; int64_t idx=pop_int(); Value top=speek();
    if(top.tag==VAL_PACK){ Pack *p=PACK(top); int len=p->len;
        if(idx<0||idx>=len){ pack_drop(p); sp--; if(tagged) push_none(); else die("get: index %lld out of bounds (len %d)",(long long)idx,len); return; }
        stack[sp-1]=pack_get(p,idx); pack_drop(p); if(tagged) push_ok(); return; }
    if(top.tag==VAL_REF){ sp--; Value h=*top.as.ref;
        if(h.tag==VAL_PACK){ Pack *p=PACK(h);
            if(idx<0||idx>=p->len){ if(tagged) push_none(); else die("get: index %lld out of bounds (len %d)",(long long)idx,p->len); return; }
            stack[sp++]=pack_get(p,idx); if(tagged) push_ok(); return; }
        int s=val_slots(h),len=(int)h.as.compound.len; Value *data=top.as.ref-s+1; ElemRef ref=compound_elem(data,s,len,idx);
        if(ref.base<0) { if(tagged) push_none(); else die("get: index %lld out of bounds (len %d)",(long long)idx,len); return; }
        /* a deep copy: the binding keeps its own dicts */
        stack_room(ref.slots,"get"); deep_copy_values(&stack[sp],&data[ref.base],ref.slots); sp+=ref.slots; if(tagged) push_ok(); return; }
    int s=val_slots(top),len=(int)top.as.compound.len,base=sp-s;
    ElemRef ref=compound_elem(&stack[base],s,len,idx);
    if(ref.base<0) { deep_free_values(&stack[base],s); sp=base; if(tagged) push_none(); else die("get: index %lld out of bounds (len %d)",(long long)idx,len); return; }
    deep_free_values(&stack[base],ref.base); deep_free_values(&stack[base+ref.base+ref.slots],s-ref.base-ref.slots);
    memmove(&stack[base],&stack[base+ref.base],(size_t)ref.slots*sizeof(Value)); sp=base+ref.slots;
    if(tagged) push_ok();
}
MUST_PAIR(get)
static inline void prim_peek_impl(Frame *e, int tagged) {
    (void)e; int64_t idx=pop_int(); Value top=speek();
    if(top.tag==VAL_PACK){ Pack *p=PACK(top);
        if(idx<0||idx>=p->len){ if(tagged) push_none(); else die("peek: index %lld out of bounds (len %d)",(long long)idx,p->len); return; }
        spush(pack_get(p,idx)); if(tagged) push_ok(); return; }
    int s=val_slots(top),len=(int)top.as.compound.len,base=sp-s;
    ElemRef ref=compound_elem(&stack[base],s,len,idx);
    if(ref.base<0) { if(tagged) push_none(); else die("peek: index %lld out of bounds (len %d)",(long long)idx,len); return; }
    stack_room(ref.slots,"peek");
    /* A deep copy: the compound keeps its own boxes and dicts. */
    deep_copy_values(&stack[sp],&stack[base+ref.base],ref.slots); sp+=ref.slots;
    if(tagged) push_ok();
}
MUST_PAIR(peek)
/* [old][rest][new] at the top of the stack -> [new][rest]; old is dropped. */
static void replace_run(int old_base,int os,int vs){
    deep_free_values(&stack[old_base],os);
    int rest=sp-vs-old_base-os;
    memmove(&stack[old_base],&stack[old_base+os],(size_t)(rest+vs)*sizeof(Value)); sp-=os;
    swap_blocks(old_base,rest,vs);
}
static inline void prim_put_impl(Frame *e, int tagged) {
    (void)e; int64_t idx=pop_int(); POP_VAL(v); Value top=speek();
    if(top.tag==VAL_PACK){ Pack *p=PACK(top);
        if(idx<0||idx>=p->len){ int len=p->len; pack_drop(p); sp--; if(tagged) push_none(); else die("put: index %lld out of bounds (len %d)",(long long)idx,len); return; }
        stack[sp-1]=pack_value(pack_put(pack_room(&stack[sp-1],p->len),idx,v_top)); if(tagged) push_ok(); return; }
    int s=val_slots(top),len=(int)top.as.compound.len,base=sp-s;
    ElemRef old=compound_elem(&stack[base],s,len,idx);
    if(old.base<0) { deep_free_values(v_buf,v_s); deep_free_values(&stack[base],s); sp=base; if(tagged) push_none(); else die("put: index %lld out of bounds (len %d)",(long long)idx,len); return; }
    if(old.slots==v_s){ deep_free_values(&stack[base+old.base],v_s); VCPY(&stack[base+old.base],v_buf,v_s); if(tagged) push_ok(); return; }
    SPUSH(v_buf,v_s); replace_run(base+old.base,old.slots,v_s);
    stack[sp-1].as.compound.slots=(uint32_t)(s-old.slots+v_s); stack[sp-1].loc=0;
    if(tagged) push_ok();
}
MUST_PAIR(put)
static void prim_concat(Frame *e) {
    (void)e;
    Value t2=stack[sp-1];
    int s2=val_slots(t2),b2=sp-s2;
    Value t1=stack[b2-1];
    if(t1.tag==VAL_PACK||t2.tag==VAL_PACK){
        /* a list of numbers in slots is empty */
        if(!list_len(t2)){ if(t2.tag==VAL_PACK) pack_drop(PACK(t2)); sp--; return; }
        if(!list_len(t1)){ if(t1.tag==VAL_PACK) pack_drop(PACK(t1)); stack[sp-2]=t2; sp--; return; }
        Pack *b=PACK(t2); int n=list_len(t1); Pack *a=pack_room(&stack[sp-2],(int64_t)n+b->len);
        if(a->kind==b->kind){ size_t z=(size_t)pack_size(a->kind); memcpy(PACK_B(a)+(size_t)n*z,b->w,(size_t)b->len*z); a->len+=b->len; }
        else {
            if((int64_t)n+b->len>PACK_MAX/pack_size(PK_INT)) pack_alloc(PK_INT,(int64_t)n+b->len); /* names the limit */
            for(int i=0;i<b->len;i++){ a=pack_put(a,n+i,pack_get(b,i)); a->len++; } }
        pack_drop(b); sp--; stack[sp-1]=pack_value(a); return; }
    memmove(&stack[b2-1],&stack[b2],(size_t)(s2-1)*sizeof(Value)); sp--;
    t2.as.compound.len+=t1.as.compound.len; t2.as.compound.slots=(uint32_t)(val_slots(t1)+s2-1); t2.loc=0;
    stack[sp-1]=t2;
}
static void prim_slice_n(int take) {
    int64_t n=pop_int(); Value top=speek();
    const char *label=take?"take-n":"drop-n";
    if(top.tag==VAL_PACK){ Pack *p=PACK(top);
        if(n<0) die("%s: count %lld is negative", label, (long long)n);
        if(n>p->len) n=p->len;
        int from=take?0:(int)n, k=take?(int)n:p->len-(int)n; size_t z=(size_t)pack_size(p->kind);
        if(k==p->len) return;
        /* take-n copies what it keeps, so a short piece never holds a long block */
        if(p->refs==1&&!take){ memmove(p->w,PACK_B(p)+(size_t)from*z,(size_t)k*z); p->len=k; }
        else { stack[sp-1]=pack_value(pack_slice(p,from,k,k)); pack_drop(p); }
        return; }
    int s=val_slots(top),len=(int)top.as.compound.len,base=sp-s;
    if(n<0) die("%s: count %lld is negative", label, (long long)n);
    if(n>len) n=len;
    int start=take?0:(int)n, end_i=take?(int)n:len;
    int lo = start<len ? compound_elem(&stack[base],s,len,start).base : s-1;
    int hi = end_i<len ? compound_elem(&stack[base],s,len,end_i).base : s-1;
    int nslots = hi-lo;
    deep_free_values(&stack[base],lo); deep_free_values(&stack[base+hi],s-hi);
    if(lo>0&&nslots>0) memmove(&stack[base],&stack[base+lo],(size_t)nslots*sizeof(Value));
    sp=base+nslots;
    spush(val_compound(VAL_LIST,end_i-start,nslots+1));
}
/* Reverse every slot, which also reverses each element; then flip each element
   back. Its header, now first, gives its size. */
static void prim_reverse(Frame *e){
    (void)e; Value top=speek();
    if(top.tag==VAL_PACK){ Pack *p=pack_room(&stack[sp-1],PACK(top)->len);
        if(p->kind==PK_BYTE) for(int i=0,j=p->len-1;i<j;i++,j--){ unsigned char t=PACK_B(p)[i]; PACK_B(p)[i]=PACK_B(p)[j]; PACK_B(p)[j]=t; }
        else if(p->kind==PK_INT) for(int i=0,j=p->len-1;i<j;i++,j--){ int64_t t=p->w[i]; p->w[i]=p->w[j]; p->w[j]=t; }
        else for(int i=0,j=p->len-1;i<j;i++,j--){ double t=PACK_F(p)[i]; PACK_F(p)[i]=PACK_F(p)[j]; PACK_F(p)[j]=t; }
        return; }
    int s=val_slots(top),len=(int)top.as.compound.len,p=sp-s;
    slot_reverse(&stack[p],s-1);
    for(int i=0;i<len;i++){ int n=val_slots(stack[p]); slot_reverse(&stack[p],n); p+=n; }
}
/* a b zip: [a0 b0] [a1 b1] ... as long as the shorter list. One pass over each;
   reading element i by index walks a list whose elements span several slots. */
static void prim_zip(Frame *e){
    (void)e;
    POP_VAL(b);
    POP_VAL(a);
    int la=list_len(a_top),lb=list_len(b_top),n=la<lb?la:lb,p0=sp;
    int *sa=elem_starts(a_buf,a_s,la),*sb=elem_starts(b_buf,b_s,lb);
    for(int i=0;i<n;i++){ int q=sp; push_elem(a_top,a_buf,sa,i); push_elem(b_top,b_buf,sb,i); spush(val_compound(VAL_LIST,2,sp-q+1)); pack_top(); }
    if(a_top.tag==VAL_PACK) pack_drop(PACK(a_top)); else if(la>n) deep_free_values(&a_buf[sa?sa[n]:n],(sa?sa[la]:la)-(sa?sa[n]:n));
    if(b_top.tag==VAL_PACK) pack_drop(PACK(b_top)); else if(lb>n) deep_free_values(&b_buf[sb?sb[n]:n],(sb?sb[lb]:lb)-(sb?sb[n]:n));
    spush(val_compound(VAL_LIST,n,sp-p0+1));
}
static void prim_range(Frame *e){(void)e;int64_t end=pop_int(),start=pop_int();
    uint64_t n=end>start?(uint64_t)end-(uint64_t)start:0;
    if(!n){ spush(val_compound(VAL_LIST,0,1)); return; }
    if(n>PACK_MAX/8) die("range: %lld to %lld makes %llu ints, but a list holds at most %d. Make a smaller range.",(long long)start,(long long)end,(unsigned long long)n,PACK_MAX/8);
    Pack *p=pack_alloc(start>=0&&end<=256?PK_BYTE:PK_INT,(int64_t)n); p->len=(int)n;
    if(p->kind==PK_BYTE) for(int i=0;i<p->len;i++) PACK_B(p)[i]=(unsigned char)(start+i); else for(int i=0;i<p->len;i++) p->w[i]=start+i;
    spush(pack_value(p));}
static void prim_each(Frame *env) {
    POP_BODY(fn);
    POP_VAL(list);
    int len=list_len(list_top),*st=elem_starts(list_buf,list_s,len),rb=sp;
    for(int i=0;i<len;i++){ push_elem(list_top,list_buf,st,i); eval_body(fn_buf,fn_s,env); }
    if(list_top.tag==VAL_PACK) pack_drop(PACK(list_top));
    spush(val_compound(VAL_LIST,len,sp-rb+1)); pack_top();
}
static void prim_fold(Frame *env) {
    POP_BODY(fn); POP_VAL(init);
    POP_VAL(list);
    int len=list_len(list_top),*st=elem_starts(list_buf,list_s,len);
    SPUSH(init_buf,init_s);
    for(int i=0;i<len;i++){ push_elem(list_top,list_buf,st,i); eval_body(fn_buf,fn_s,env); }
    if(list_top.tag==VAL_PACK) pack_drop(PACK(list_top));
}
/* The predicate takes a copy of each element; the list keeps the element when it leaves a nonzero int. */
static void prim_filter(Frame *env) {
    POP_BODY(fn);
    POP_VAL(list);
    if(list_top.tag==VAL_PACK){ Pack *p=pack_room(&list_top,PACK(list_top)->len); int kept=0;
        for(int i=0;i<p->len;i++){ Value v=pack_get(p,i); spush(v); eval_body(fn_buf,fn_s,env); if(spop().as.i) p=pack_put(p,kept++,v); }
        p->len=kept; spush(pack_value(p)); return; }
    int len=(int)list_top.as.compound.len,*st=elem_starts(list_buf,list_s,len),rb=sp,kept=0;
    for(int i=0;i<len;i++){
        int b=st?st[i]:i,n=st?st[i+1]-st[i]:1;
        stack_room(n,"filter"); deep_copy_values(&stack[sp],&list_buf[b],n); sp+=n;
        eval_body(fn_buf,fn_s,env);
        Value keep=spop();
        if(keep.as.i){ SPUSH(&list_buf[b],n); kept++; } else deep_free_values(&list_buf[b],n);
    }
    spush(val_compound(VAL_LIST,kept,sp-rb+1)); pack_top();
}
static int sort_cmp(const void *a,const void *b) { int64_t x=*(const int64_t*)a, y=*(const int64_t*)b; return (x>y)-(x<y); }
static void prim_sort(Frame *e){
    (void)e; Value top=speek(); if(top.tag!=VAL_PACK) return; /* an empty list */
    Pack *p=pack_room(&stack[sp-1],PACK(top)->len);
    if(p->kind==PK_INT){ qsort(p->w,(size_t)p->len,sizeof(int64_t),sort_cmp); return; }
    int count[256]={0}; for(int i=0;i<p->len;i++) count[PACK_B(p)[i]]++;
    for(int b=0,k=0;b<256;b++) while(count[b]--) PACK_B(p)[k++]=(unsigned char)b;
}
static inline void prim_indexof_impl(Frame *e, int tagged) {
    (void)e; POP_VAL(val); Value top=speek();
    if(top.tag==VAL_PACK){ Pack *p=PACK(top); int r=-1;
        if(p->kind==PK_BYTE){ unsigned char *hit=(uint64_t)val_top.as.i<=255?memchr(PACK_B(p),(int)val_top.as.i,(size_t)p->len):NULL; if(hit) r=(int)(hit-PACK_B(p)); }
        else for(int i=0;i<p->len&&r<0;i++) if(p->kind==PK_INT?p->w[i]==val_top.as.i:PACK_F(p)[i]==val_top.as.f) r=i;
        pack_drop(p); sp--;
        if(r<0) { if(tagged) push_none(); else die("index-of: element not found"); }
        else { spush(val_int(r)); if(tagged) push_ok(); }
        return; }
    int s=val_slots(top),len=(int)top.as.compound.len,base=sp-s,r=-1,*st=elem_starts(&stack[base],s,len);
    for(int i=0;i<len&&r<0;i++){int b=st?st[i]:i,n=st?st[i+1]-st[i]:1;if(val_equal(&stack[base+b],n,val_buf,val_s))r=i;}
    deep_free_values(&stack[base],s); deep_free_values(val_buf,val_s); sp=base;
    if(r<0) { if(tagged) push_none(); else die("index-of: element not found"); }
    else { spush(val_int(r)); if(tagged) push_ok(); }
}
MUST_PAIR(indexof)
/* The part of a record or a slot list that a literal key names: a field, or an element. The checker proves it is there. */
static ElemRef part_ref(Value *data, int slots, Value key) {
    int len=(int)data[slots-1].as.compound.len;
    return key.tag==VAL_SYM ? record_field(data,slots,len,key.as.sym) : compound_elem(data,slots,len,key.as.i);
}
static void prim_at(Frame *env) {
    (void)env; Value key=spop(), top=stack[sp-1];
    if(top.tag==VAL_PACK){ stack[sp-1]=pack_get(PACK(top),key.as.i); pack_drop(PACK(top)); return; }
    int s=val_slots(top),base=sp-s; ElemRef ref=part_ref(&stack[base],s,key);
    deep_free_values(&stack[base],ref.base); deep_free_values(&stack[base+ref.base+ref.slots],s-ref.base-ref.slots);
    memmove(&stack[base],&stack[base+ref.base],(size_t)ref.slots*sizeof(Value));
    sp=base+ref.slots;
}
/* A copy of one part of data, which stays whole: `dup 'k at` and `name 'k at` read a field or an element
   without a copy of the rest (VF_AT). */
__attribute__((noinline)) static void at_copy(Value *data, int slots, Value key) {
    if(data[slots-1].tag==VAL_PACK){ spush(pack_get(PACK(data[slots-1]),key.as.i)); return; }
    ElemRef ref=part_ref(data,slots,key); stack_room(ref.slots,"at");
    deep_copy_values(&stack[sp],&data[ref.base],ref.slots); sp+=ref.slots;
}
/* [whole][value] -> [whole'] with value as the part key names: the value moves over the old one. */
static void part_put(Value key) {
    int v_s=val_slots(stack[sp-1]),v_base=sp-v_s;
    Value top=stack[v_base-1];
    if(top.tag==VAL_PACK){ Value v=spop(); stack[sp-1]=pack_value(pack_put(pack_room(&stack[sp-1],PACK(top)->len),key.as.i,v)); return; }
    int s=val_slots(top),base=v_base-s; ElemRef ex=part_ref(&stack[base],s,key);
    top.loc=0;
    int old_base=base+ex.base,os=ex.slots;
    if(os==v_s) { deep_free_values(&stack[old_base],os); memmove(&stack[old_base],&stack[v_base],(size_t)v_s*sizeof(Value)); sp=v_base; return; }
    replace_run(old_base,os,v_s);
    top.as.compound.slots=(uint32_t)(s-os+v_s); stack[sp-1]=top;
}
static void prim_into(Frame *e) { (void)e; part_put(spop()); }
/* The part moves out to the body, so a list in it has no second holder and the body writes it in place. What stays
   behind is a run of the same size that owns nothing; an error report shows it as '... */
static void prim_edit(Frame *env) {
    Value key=spop(); POP_BODY(fn); Value top=speek();
    if(top.tag==VAL_PACK){ spush(pack_get(PACK(top),key.as.i)); eval_body(fn_buf,fn_s,env); part_put(key); return; }
    int s=val_slots(top),base=sp-s; ElemRef ref=part_ref(&stack[base],s,key); Value *part=&stack[base+ref.base];
    stack_room(ref.slots,"edit");
    VCPY(&stack[sp],part,ref.slots); sp+=ref.slots;
    for(int i=0;i<ref.slots;i++) part[i]=val_sym(S_HOLE);
    if(ref.slots>1) part[ref.slots-1]=val_compound(VAL_LIST,(uint32_t)ref.slots-1,(uint32_t)ref.slots);
    eval_body(fn_buf,fn_s,env);
    part_put(key);
}
typedef struct BoxData { Value *data; int slots; } BoxData;
static void prim_box(Frame *e){(void)e;Value top=speek();int s=val_slots(top);BoxData *bd=xalloc(sizeof(BoxData),"a box");bd->data=xalloc((size_t)s*sizeof(Value),"the values of a box");bd->slots=s;VCPY(bd->data,&stack[sp-s],s);sp-=s;Value v;v.tag=VAL_BOX;v.loc=0;v.as.box=bd;spush(v);}
static void prim_free(Frame *e){
    (void)e;Value v=spop();
    BoxData *bd=(BoxData*)v.as.box;deep_free_values(bd->data,bd->slots);free(bd->data);free(bd);
}
#define BOX_UNPACK(who) POP_BODY(fn); Value box_val=spop();  \
    BoxData *bd=(BoxData*)box_val.as.box; stack_room(bd->slots,who)
/* The body reads a deep copy; the box keeps its own. */
static void prim_lend(Frame *env) {
    BOX_UNPACK("lend"); int sp0=sp;
    deep_copy_values(&stack[sp],bd->data,bd->slots); sp+=bd->slots;
    eval_body(fn_buf,fn_s,env);
    stack_room(1,"lend");
    memmove(&stack[sp0+1],&stack[sp0],(size_t)(sp-sp0)*sizeof(Value));
    stack[sp0]=box_val; sp++;
}
/* The body takes ownership of the contents and returns the replacement. */
static void prim_mutate(Frame *env) {
    BOX_UNPACK("mutate"); SPUSH(bd->data,bd->slots); free(bd->data); bd->data=NULL;
    eval_body(fn_buf,fn_s,env);
    int ns=val_slots(stack[sp-1]);
    bd->data=malloc((size_t)ns*sizeof(Value)); if(!bd->data) die("mutate: out of memory for %d values", ns);
    bd->slots=ns; VCPY(bd->data,&stack[sp-ns],ns); sp-=ns; spush(box_val);
}
static DictData *dict_clone(DictData *orig);
/* Boxes and dicts nest through their contents, and both walks recurse in C, so both stop at a fixed depth. */
#define BOX_DEPTH_MAX 512
static int box_walk_depth = 0;
static void deep_copy_values(Value *dst, const Value *src, int slots) {
    VCPY(dst,src,slots);
    if(++box_walk_depth > BOX_DEPTH_MAX){ box_walk_depth=0;
        die("boxes and dicts nest more than %d deep here, so this value cannot be copied. Flatten the data: keep the items in one list or dict and refer to them by key.", BOX_DEPTH_MAX); }
    for(int i=0;i<slots;i++){
        if(dst[i].tag==VAL_TUPLE) frame_ref(dst[i].as.compound.env);
        else if(dst[i].tag==VAL_BOX){
            BoxData *o=(BoxData*)dst[i].as.box; BoxData *c=xalloc(sizeof(BoxData),"a copy of a box");
            c->slots=o->slots; c->data=xalloc((size_t)o->slots*sizeof(Value),"the values of a copy of a box");
            deep_copy_values(c->data,o->data,o->slots); dst[i].as.box=c;
        } else if(dst[i].tag==VAL_DICT){
            dst[i].as.box=dict_clone((DictData*)dst[i].as.box);
        } else if(dst[i].tag==VAL_PACK) PACK(dst[i])->refs++;
    }
    box_walk_depth--;
}
static void deep_free_owned(Value *vals, int slots) {
    if(++box_walk_depth > BOX_DEPTH_MAX){ box_walk_depth=0;
        dying=1; /* The walk has freed part of what the stack holds, so die prints no stack. */
        die("boxes and dicts nest more than %d deep here, so this value cannot be freed. Flatten the data: keep the items in one list or dict and refer to them by key.", BOX_DEPTH_MAX); }
    for(int i=0;i<slots;i++){
        if(vals[i].tag==VAL_TUPLE) frame_drop(vals[i].as.compound.env);
        else if(vals[i].tag==VAL_DICT) dict_data_free((DictData*)vals[i].as.box);
        else if(vals[i].tag==VAL_PACK) pack_drop(PACK(vals[i]));
        else if(vals[i].tag==VAL_BOX){
            BoxData *bd=(BoxData*)vals[i].as.box;
            deep_free_values(bd->data,bd->slots); free(bd->data); free(bd);
        }
    }
    box_walk_depth--;
}
/* ---- DICT ---- */
static uint32_t dict_hash(const char *key, int klen) {
    uint32_t h=2166136261u; for(int i=0;i<klen;i++){h^=(uint8_t)key[i]; h*=16777619u;} return h;
}
static int dict_probe(DictData *dd, const char *key, int klen) {
    /* returns index of matching entry, or first empty slot on the probe chain */
    if(dd->cap==0) return -1;
    uint32_t h=dict_hash(key,klen); int mask=dd->cap-1, i=(int)(h&mask);
    for(int n=0;n<dd->cap;n++){
        DictEntry *e=&dd->entries[i];
        if(!e->key) return i;
        if(e->klen==klen && memcmp(e->key,key,klen)==0) return i;
        i=(i+1)&mask;
    }
    return -1;
}
static void dict_grow(DictData *dd) {
    int old_cap=dd->cap; DictEntry *old=dd->entries;
    dd->cap = old_cap? old_cap*2 : 8;
    dd->entries = xalloc((size_t)dd->cap*sizeof(DictEntry), "the entries of a dict");
    dd->len = 0;
    for(int i=0;i<old_cap;i++){
        DictEntry *e=&old[i]; if(!e->key) continue;
        int j=dict_probe(dd,e->key,e->klen);
        dd->entries[j]=*e; dd->len++;
    }
    free(old);
}
/* Takes ownership of vals' boxes and dicts. */
static void dict_put(DictData *dd, const char *key, int klen, Value *vals, int nvals) {
    if(dd->cap==0 || (dd->len+1)*10 >= dd->cap*7) dict_grow(dd);
    int i=dict_probe(dd,key,klen);
    DictEntry *e=&dd->entries[i];
    if(e->key){ deep_free_values(e->vals,e->nvals); free(e->vals); }
    else { e->key=xalloc((size_t)klen,"a dict key"); if(klen) memcpy(e->key,key,klen); e->klen=klen; dd->len++; }
    e->vals=xalloc((size_t)nvals*sizeof(Value),"a dict value"); e->nvals=nvals; VCPY(e->vals,vals,nvals);
}
static DictEntry *dict_get(DictData *dd, const char *key, int klen) {
    int i=dict_probe(dd,key,klen); if(i<0) return NULL;
    return dd->entries[i].key ? &dd->entries[i] : NULL;
}
static void dict_free_entry_contents(DictEntry *e) {
    if(!e->key) return;
    deep_free_values(e->vals,e->nvals);
    free(e->key); free(e->vals); e->key=NULL; e->vals=NULL; e->klen=0; e->nvals=0;
}
static void dict_del(DictData *dd, const char *key, int klen) {
    if(dd->cap==0) return;
    int i=dict_probe(dd,key,klen); if(i<0 || !dd->entries[i].key) return;
    dict_free_entry_contents(&dd->entries[i]);
    dd->len--;
    /* rehash tail of probe chain */
    int mask=dd->cap-1, j=(i+1)&mask;
    while(dd->entries[j].key){
        DictEntry tmp=dd->entries[j]; dd->entries[j].key=NULL; dd->entries[j].vals=NULL;
        dd->len--;
        int k=dict_probe(dd,tmp.key,tmp.klen);
        dd->entries[k]=tmp; dd->len++;
        j=(j+1)&mask;
    }
}
/* Same capacity, so every entry keeps its slot. */
static DictData *dict_clone(DictData *orig) {
    DictData *c=xalloc(sizeof(DictData),"a copy of a dict"); c->cap=orig->cap; c->len=orig->len;
    if(orig->cap) c->entries=xalloc((size_t)orig->cap*sizeof(DictEntry),"the entries of a copy of a dict");
    for(int i=0;i<orig->cap;i++){
        DictEntry *o=&orig->entries[i],*n=&c->entries[i]; if(!o->key) continue;
        n->key=xalloc((size_t)o->klen,"a dict key"); memcpy(n->key,o->key,o->klen); n->klen=o->klen;
        n->vals=xalloc((size_t)o->nvals*sizeof(Value),"a dict value"); n->nvals=o->nvals; deep_copy_values(n->vals,o->vals,o->nvals);
    }
    return c;
}
static unsigned char *pop_byte_list_buf(const char *who, int *out_len) {
    /* A refused list stays whole on the stack for the report. */
    Value top=speek(); Pack *p=top.tag==VAL_PACK?PACK(top):NULL; int len=p?p->len:0;
    unsigned char *buf=malloc(len?(size_t)len:1); if(!buf) die("%s: out of memory for %d bytes",who,len);
    if(p&&p->kind==PK_BYTE) memcpy(buf,PACK_B(p),(size_t)len);
    else for(int i=0;i<len;i++){ int64_t c=p->w[i]; if(c<0||c>255){ free(buf); die("%s: byte %d is %lld, outside 0-255",who,i,(long long)c); } buf[i]=(unsigned char)c; }
    if(p) pack_drop(p);
    sp--; *out_len=len; return buf;
}
static void prim_fail(Frame *e) {
    /* The text stays on the stack for the report. */
    (void)e; if(speek().tag==VAL_PACK) PACK(speek())->refs++;
    int n; char *msg=(char*)pop_byte_list_buf("fail",&n); sp++;
    if(!n) die("fail: the text is empty; expected a message");
    for(int i=0;i<n;i++) if(!msg[i]) die("fail: the text holds a NUL byte at offset %d; expected text without NUL bytes", i);
    die("%.*s", n, msg);
}
static void push_byte_list(const unsigned char *buf, size_t len) {
    if (len) spush(pack_bytes(buf, len)); else spush(val_compound(VAL_LIST, 0, 1));
}
static void push_c_string(const char *s) { push_byte_list((const unsigned char*)s, strlen(s)); }
static void push_fail(const char *msg) { push_c_string(msg); push_no(); }
static void prim_float_str(Frame *e){(void)e;char b[40];float_text(b,sizeof b,pop_float());push_c_string(b);}
static Value dict_val(DictData *dd){Value v={0};v.tag=VAL_DICT;v.loc=0;v.as.box=dd;return v;}
static void prim_dict(Frame *e){(void)e;DictData *dd=xalloc(sizeof(DictData),"a dict");spush(dict_val(dd));}
static void prim_insert(Frame *e) {
    (void)e; POP_VAL(val); int klen; char *key=(char*)pop_byte_list_buf("insert",&klen);
    Value dv=speek();
    DictData *dd=(DictData*)dv.as.box;
    dict_put(dd,key,klen,val_buf,val_s);
    free(key);
}
static void prim_of(Frame *e) {
    (void)e; int klen; char *key=(char*)pop_byte_list_buf("of",&klen);
    Value dv=speek();
    DictData *dd=(DictData*)dv.as.box;
    DictEntry *ent=dict_get(dd,key,klen);
    if(!ent){ push_byte_list((const unsigned char*)key,(size_t)klen); free(key); push_no(); return; }
    free(key);
    /* A deep copy: the dict keeps its own boxes and dicts. */
    stack_room(ent->nvals,"of");
    deep_copy_values(&stack[sp],ent->vals,ent->nvals); sp+=ent->nvals; push_ok();
}
static void prim_remove(Frame *e) {
    (void)e; int klen; char *key=(char*)pop_byte_list_buf("remove",&klen);
    Value dv=speek();
    DictData *dd=(DictData*)dv.as.box;
    dict_del(dd,key,klen); free(key);
}
static void prim_entries(Frame *e) {
    (void)e; Value dv=speek();
    DictData *dd=(DictData*)dv.as.box;
    int rb=sp, count=0;
    for(int i=0;i<dd->cap;i++){DictEntry *ent=&dd->entries[i]; if(!ent->key) continue;
        int p0=sp; spush(val_sym(S_KEY)); push_byte_list((const unsigned char*)ent->key,(size_t)ent->klen);
        stack_room(ent->nvals+2,"dict-entries"); spush(val_sym(S_VALUE));
        deep_copy_values(&stack[sp],ent->vals,ent->nvals); sp+=ent->nvals;
        spush(val_compound(VAL_RECORD,2,sp-p0+1)); count++;}
    spush(val_compound(VAL_LIST,count,sp-rb+1));
}
static void dict_data_free(DictData *dd) {
    for(int i=0;i<dd->cap;i++) dict_free_entry_contents(&dd->entries[i]);
    free(dd->entries); free(dd);
}
/* ---- EVAL ---- */
/* --profile: a call tree of words and primitives. Each node holds its self time; every enter and
   leave charges the time since the last one to the current node. An edge to a word already on the
   path points back at that ancestor, so recursion folds into one node. */
#define PROF_NODES (1<<18)
#define PROF_SLOTS (1<<19)
static int prof_on, prof_cur, prof_nodes = 1, prof_edges, prof_sp;
static int prof_parent[PROF_NODES], prof_stack[4*EVAL_DEPTH_MAX];
static uint32_t prof_sym[PROF_NODES]; static uint64_t prof_ns[PROF_NODES], prof_last;
static int slot_from[PROF_SLOTS], slot_to[PROF_SLOTS]; static uint32_t slot_sym[PROF_SLOTS];
static uint64_t prof_now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec*1000000000u + (uint64_t)t.tv_nsec; }
static void prof_charge(void) { uint64_t now = prof_now(); prof_ns[prof_cur] += now - prof_last; prof_last = now; }
static void prof_enter(uint32_t sym) {
    prof_charge();
    if (prof_sp == (int)(sizeof prof_stack / sizeof prof_stack[0])) die("--profile: calls nested more than %d deep", prof_sp);
    prof_stack[prof_sp++] = prof_cur;
    uint32_t h = ((uint32_t)prof_cur * 2654435761u ^ sym) & (PROF_SLOTS-1);
    for (; slot_to[h]; h = (h+1) & (PROF_SLOTS-1))
        if (slot_from[h] == prof_cur && slot_sym[h] == sym) { prof_cur = slot_to[h]-1; return; }
    /* Only a word can recur; a primitive under itself, like `if` in a branch of `if`, is a new frame. */
    int to = prim_fns[sym] ? 0 : prof_cur; while (to && prof_sym[to] != sym) to = prof_parent[to];
    if (!to) {
        if (prof_nodes == PROF_NODES) die("--profile: more than %d distinct call paths", PROF_NODES);
        to = prof_nodes++; prof_parent[to] = prof_cur; prof_sym[to] = sym;
    }
    if (++prof_edges > PROF_SLOTS/2) die("--profile: more than %d call edges", PROF_SLOTS/2);
    slot_from[h] = prof_cur; slot_sym[h] = sym; slot_to[h] = to+1; prof_cur = to;
}
static void prof_leave(void) { prof_charge(); prof_cur = prof_stack[--prof_sp]; }
/* Folded stacks for flamegraph.pl: one `a;b;c nanoseconds` line per node that took time. */
static void prof_report(void) {
    prof_charge();
    int *path = malloc(sizeof(int) * (size_t)prof_nodes); if (!path) return;
    for (int n = 1; n < prof_nodes; n++) {
        if (!prof_ns[n]) continue;
        int d = 0; for (int a = n; a; a = prof_parent[a]) path[d++] = a;
        while (d--) { fputs(sym_name(prof_sym[path[d]]), stderr); fputc(d ? ';' : ' ', stderr); }
        fprintf(stderr, "%llu\n", (unsigned long long)prof_ns[n]);
    }
    free(path);
}
static inline __attribute__((always_inline)) void dispatch_word(uint32_t sym, Frame *env) {
    Binding *b=frame_lookup(env,sym); Value *v=b->vals; int s=b->slots;
    if(!b->word){
        if(s==1&&sp<STACK_MAX&&(v->tag<=VAL_SYM||v->tag==VAL_PACK)){ if(v->tag==VAL_PACK) PACK(*v)->refs++; stack[sp++]=*v; return; }
        if(b->heap){ stack_room(s,sym_name(sym)); deep_copy_values(&stack[sp],v,s); sp+=s; } else { SPUSH(v,s); if(b->tuples) for(int i=0;i<s;i++) if(v[i].tag==VAL_TUPLE) frame_ref(v[i].as.compound.env); } return; }
    if(LOC_FID(current_loc)!=FID_PRELUDE) user_loc=current_loc;
    eval_body(v,s,env);
}
/* Under --profile, build_tuple leaves primitives unresolved, so every word arrives here.
   A separate function keeps eval_in's hot loop as it is. */
__attribute__((noinline)) static void prof_dispatch(uint32_t sym, Frame *env) {
    /* The checker refuses a binding named like a primitive, so a primitive is never shadowed. */
    if(prim_fns[sym]){ prof_enter(sym); prim_fns[sym](env); prof_leave(); return; }
    Binding *b=frame_lookup(env,sym);
    if(!b || !b->word){ dispatch_word(sym,env); return; }
    prof_enter(sym); dispatch_word(sym,env); prof_leave();
}
static void eval_body(Value *body, int slots, Frame *env) {
    Value hdr=body[slots-1];
    eval_in(body, slots, hdr.as.compound.env?hdr.as.compound.env:env);
}
/* A [...] or {...} literal's code runs in the running frame, and what it leaves becomes one list or record. */
__attribute__((noinline)) static void lit_run(Value *code, int slots, Frame *ee) {
    Value hdr=code[slots-1]; int base=sp,n=0,rec=!(hdr.flags&VF_LIST);
    eval_in(code,slots,ee); current_loc=hdr.loc;
    /* a record's key is one slot before its value */
    for(int p=sp;p>base;n++) p-=val_slots(stack[p-1])+rec;
    spush(val_compound(rec?VAL_RECORD:VAL_LIST,n,sp-base+1)); stack[sp-1].loc=hdr.loc;
    if(!rec) pack_top();
}
/* A body's string literals belong to the body; each pushed copy counts them. Kept out of eval_run's loop. */
__attribute__((noinline)) static void pack_ref_run(Value *v, int n) { for (int i = 0; i < n; i++) if (v[i].tag == VAL_PACK) PACK(v[i])->refs++; }
/* A body or a clause record a primitive took is used up: the string literals its run holds go with it.
   Its tuples' frames are not dropped here; eval_run drops the header's. */
__attribute__((noinline)) static void staged_free_packs(Value *h) {
    int n = val_slots(*h); for (Value *v = h - n + 1; v < h; v++) if (v->tag == VAL_PACK) pack_drop(PACK(*v));
}
/* Each body's element starts, made once by build_tuple. A body never changes once built, and its header's
   flags carry its index from bit 8 up, so every copy finds them; 0 means every element is one slot.
   main allocates it, with slot 0 NULL. */
static int body_starts_n = 1, body_starts_cap;
/* The word before `key at`, and the read, in one step; 0 when the name is a word, which runs first. */
__attribute__((noinline)) static int at_run(uint32_t sym, Value key, Frame *ee) {
    if(key.tag==VAL_XT) key=frame_lookup(ee,key.as.xt.sym)->vals[0];
    if(sym!=S_DUP&&sym!=S_OVER){ Binding *b=frame_lookup(ee,sym); if(b->word) return 0; at_copy(b->vals,b->slots,key); return 1; }
    int end=sp; if(sym==S_OVER) end-=val_slots(stack[sp-1]);
    int s=val_slots(stack[end-1]); at_copy(&stack[end-s],s,key); return 1;
}
static void eval_run(Value *body, int slots, Frame *ee) {
    if(++eval_depth > EVAL_DEPTH_MAX) die("recursion depth exceeded (%d levels)", EVAL_DEPTH_MAX);
    c_stack_check("in a nested call");
    int len=(int)body[slots-1].as.compound.len;
    int a0=asp,*st=body_starts[body[slots-1].flags>>8];
    for(int k=0;k<len;k++){
        int eo=k,es=1; if(st){eo=st[k];es=st[k+1]-st[k];}
        const Value *ep=&body[eo+es-1];
        if(ep->tag<=VAL_SYM){
            if(sp>=STACK_MAX){ current_loc=ep->loc; die("stack overflow: all %d value slots are in use", STACK_MAX); }
            stack[sp++]=*ep; continue;
        }
        if(ep->loc) current_loc=ep->loc;
        if(ep->tag==VAL_XT){
            int a1=asp,s0=staged_n;
            if(ep->as.xt.fn) ep->as.xt.fn(ee);
            else if(ep->as.xt.sym==S_LET){
                uint32_t n=pop_sym();
                int ds=val_slots(stack[sp-1]);
                /* A body written right before the name makes a word. */
                int word = stack[sp-1].tag==VAL_TUPLE && k>=2 && body[st?st[k-1]-1:k-2].tag==VAL_TUPLE;
                sp-=ds; frame_bind(ee,n,&stack[sp],ds,word);
            }
            else if(ep->flags&VF_REF){
                Binding *b=frame_lookup(ee,ep->as.xt.sym); if(sp>=STACK_MAX) die("stack overflow: all %d value slots are in use", STACK_MAX);
                stack[sp].tag=VAL_REF; stack[sp++].as.ref=&b->vals[b->slots-1]; continue; }
            else if(ep->flags&VF_AT && at_run(ep->as.xt.sym,body[st?st[k+1]:k+1],ee)){ k+=2; continue; }
            else if(__builtin_expect(prof_on,0)) prof_dispatch(ep->as.xt.sym,ee);
            else dispatch_word(ep->as.xt.sym,ee);
            /* the bodies the primitive took are used up */
            while(staged_n>s0){ Value *h=&aux[staged[--staged_n]]; if(h->tag==VAL_TUPLE) frame_drop(h->as.compound.env); if(h->flags&VF_PACK) staged_free_packs(h); }
            asp=a1;
        } else if(is_compound(ep->tag)){
            /* `{clauses} case`, `{...} if`, `(body) pthen`, `(body) dip`, `(then) (else) if` and `(pred) (body) while`
               written in place run from this body rather than copy their bodies to the stack and then to the aux
               stack. A body's header holds the frame it was built in, so these run in ee. */
            if(k+1<len){
                if(ep->flags&VF_COND && body[(st?st[k+2]:k+2)-1].as.xt.fn==prim_if){ int a1=asp; cond_run(&body[eo],es,ee); asp=a1; k++; continue; }
                const Value *b1=&body[(st?st[k+2]:k+2)-1];
                if(b1->tag==VAL_XT && ((ep->tag==VAL_RECORD && b1->as.xt.fn==prim_case) || (ep->tag==VAL_TUPLE && (b1->as.xt.fn==prim_pthen || b1->as.xt.fn==prim_dip)))){
                    if(b1->loc) current_loc=b1->loc;
                    int a1=asp; if(ep->tag==VAL_RECORD) case_run(&body[eo],es,ee); else if(b1->as.xt.fn==prim_pthen) pthen_run(&body[eo],es,ee); else dip_run(&body[eo],es,ee); asp=a1;
                    k++; continue;
                }
            }
            if(ep->tag==VAL_TUPLE && k+2<len){
                int e2=st?st[k+2]:k+2, s2=st?st[k+3]-st[k+2]:1, e1=st?st[k+1]:k+1, s1=e2-e1;
                const Value *b2=&body[e2+s2-1];
                if(b2->tag==VAL_XT && body[e2-1].tag==VAL_TUPLE && !(body[e2-1].flags&VF_COND) && (b2->as.xt.fn==prim_if || b2->as.xt.fn==prim_while)){
                    if(b2->loc) current_loc=b2->loc;
                    if(b2->as.xt.fn==prim_if){ Value c=spop(); if(c.as.i) eval_in(&body[eo],es,ee); else eval_in(&body[e1],s1,ee); }
                    else for(;;){ eval_in(&body[eo],es,ee); if(!pop_int()) break; eval_in(&body[e1],s1,ee); }
                    k+=2; continue;
                }
            }
            /* a literal's code is never one of the bodies above: the checker refuses `[x] dip` and `[x] (y) if` */
            if(ep->flags&(VF_LIST|VF_REC)){ lit_run(&body[eo],es,ee); continue; }
            SPUSH(&body[eo],es);
            if(ep->tag==VAL_TUPLE){ stack[sp-1].as.compound.env=ee; frame_ref(ee); }
            if(ep->flags&VF_PACK) pack_ref_run(&stack[sp-es],es-1);
        } else { PACK(*ep)->refs++; spush(pack_value(PACK(*ep))); }
    }
    asp=a0; eval_depth--;
}
/* REVIEW: Inline small prelude words at build time, only in bodies that no program sees as a value.
   Alternative: inline in every body. It makes `(inc) (1 plus) eq` true and changes what a pushed body
   prints. Alternative: new primitives for not neq gt ge le max min. They ran euler/14 a few percent faster
   still, but add seven primitive names.
   A prelude word whose body holds only literals, primitives, such words, and bodies of these is copied
   into the body that calls it: `over 1 neq` builds as `over 1 eq 0 eq`, with no lookup and no nested run.
   A body inside it is copied whole, so a word in that body is still looked up when it runs. The copies
   carry the call's location, so an error names the caller's line. The prelude is bound before the
   program builds, and the checker refuses a binding that shadows it. The depth bound only stops a cycle;
   the prelude's deepest chain (neq, not) is 2.
   Cost: build_tuple's `run` rules name, as tokens, the primitives that run a body and drop it: dip, pthen,
   if, while, case. A body that a primitive keeps, returns or prints must never join that list, or the
   program sees the expansion. expect.slap's body-equality asserts cover a plain body, if and case. */
static int inline_ok(uint32_t s, int depth) {
    if (prim_fns[s] || depth > 8) return 0;
    int i = frame_find(global_frame, s); if (i < 0) return 0;
    Binding *b = &global_frame->bindings[i]; Value *v = b->vals; int n = b->slots - 1;
    /* a copy that ends in a body would turn `word 'x let` into a word binding */
    if (!b->word || LOC_FID(v[n].loc) != FID_PRELUDE || (v[n].flags & VF_BINDS) || (n && v[n-1].tag == VAL_TUPLE)) return 0;
    for (int k = 0; k < n; k++) {
        if (v[k].tag <= VAL_SYM) continue;
        if (v[k].tag == VAL_TUPLE) { if (v[k].flags & (VF_BINDS | VF_LIST | VF_REC | VF_PACK | VF_COND)) return 0; continue; }
        if (v[k].tag != VAL_XT || v[k].as.xt.sym == S_LET) return 0;
        if (!v[k].as.xt.fn && !inline_ok(v[k].as.xt.sym, depth + 1)) return 0;
    }
    return 1;
}
static int inline_emit(uint32_t s, uint64_t loc) {
    Binding *b = &global_frame->bindings[frame_find(global_frame, s)]; Value *v = b->vals; int ec = 0;
    int len = (int)v[b->slots-1].as.compound.len, *st = body_starts[v[b->slots-1].flags>>8];
    for (int k = 0; k < len; k++) {
        int eo = st ? st[k] : k, es = st ? st[k+1]-st[k] : 1;
        if (es == 1 && v[eo].tag == VAL_XT && !v[eo].as.xt.fn) { ec += inline_emit(v[eo].as.xt.sym, loc); continue; }
        for (int j = eo; j < eo+es; j++) { Value c = v[j]; c.loc = loc; spush(c); }
        ec++;
    }
    return ec;
}
static int tok_prim(Token *t, int i, int end, PrimFn f) { return i < end && t[i].tag == TOK_WORD && prim_fns[t[i].as.sym] == f; }
static int tok_if_while(Token *t, int i, int end) { return tok_prim(t, i, end, prim_if) || tok_prim(t, i, end, prim_while); }
/* run: no program can see this body as a value, so a call in it may be inlined. A body is seen only when it
   is pushed: the top level, a word's body, `[...]` and `{...}` code, and the bodies of `(b) dip`, `(b) pthen`,
   `(a) (b) if` and `(p) (b) while` written in place are never pushed (eval_run's in-place forms), and a body
   inside a pushed one is seen with it. run 2 is the code of `{clauses} case` in a run-only body: ty_case
   allows only `'tag (body)` pairs there, and case_run runs each body in place, so every body in it is run-only. */
static void build_tuple(Token *toks, int start, int end, int tc, Frame *env, int run) {
    int eb=sp,ec=0,binds=0; Token *ft = (start < end) ? &toks[start] : NULL;
    for(int j=start;j<end;j++){
        Token *tt=&toks[j]; current_loc=LOC_PACK(tt->fid,tt->line,tt->col);
        switch(tt->tag){
        case TOK_INT:
            spush(with_tok(val_int(tt->as.i),tt)); ec++; break;
        case TOK_FLOAT: spush(with_tok(val_float(tt->as.f),tt)); ec++; break;
        case TOK_SYM: spush(with_tok(val_sym(tt->as.sym),tt)); ec++; break;
        case TOK_WORD:
            {
                uint32_t s=tt->as.sym; binds|=s==S_LET;
                /* A fused `X must` runs directly even under --profile, so a body holds the same values either way. */
                if(prim_must_fns[s] && j+1<end && toks[j+1].tag==TOK_WORD && toks[j+1].as.sym==S_MUST){spush(with_tok(val_xt(s,prim_must_fns[s]),tt));ec++;j++;break;}
                if(prof_on){spush(with_tok(val_xt(s,NULL),tt));ec++;break;}
                if(tt->borrow){spush(with_tok(val_xt(s,NULL),tt)); stack[sp-1].flags=VF_REF; ec++; break;}
                PrimFn pf=prim_fns[s];
                if((!pf||pf==prim_dup||pf==prim_over)&&s!=S_LET&&j+2<end&&toks[j+1].span==0&&toks[j+2].tag==TOK_WORD&&toks[j+2].as.sym==S_AT&&!inline_ok(s,0)){
                    spush(with_tok(val_xt(s,NULL),tt)); stack[sp-1].flags=VF_AT; ec++; break; }
                if(run&&inline_ok(s,0)){ec+=inline_emit(s,LOC_PACK(tt->fid,tt->line,tt->col));break;}
                spush(with_tok(val_xt(s,prim_fns[s]),tt));ec++;
            }
            break;
        case TOK_STRING:
            if(tt->as.str.len==0){ spush(with_tok(val_compound(VAL_LIST,0,1),tt)); ec++; break; }
            spush(with_tok(pack_bytes(tt->as.str.b,(size_t)tt->as.str.len),tt)); ec++; break;
        case TOK_LPAREN:{int nc=(j+toks[j].span),a=nc+1;
            int r=run==2||(run&&((a+1<end&&toks[a].tag==TOK_SYM&&toks[a+1].tag==TOK_WORD&&toks[a+1].as.sym==S_LET)
                ||tok_prim(toks,a,end,prim_dip)||tok_prim(toks,a,end,prim_pthen)
                ||(a<end&&toks[a].tag==TOK_LPAREN&&tok_if_while(toks,a+toks[a].span+1,end))
                ||(ec>0&&stack[sp-1].tag==VAL_TUPLE&&tok_if_while(toks,a,end))));
            build_tuple(toks,j+1,nc,tc,env,r);stack[sp-1].loc=LOC_PACK(tt->fid,tt->line,tt->col);ec++;j=nc;break;}
        case TOK_LBRACKET:{
            int bc=(j+toks[j].span);
            /* `[ins] [outs] effect` is a signature, which only the checker reads; so is a 'name before it */
            if(bc+1<tc&&toks[bc+1].tag==TOK_LBRACKET){int oc=bc+1+toks[bc+1].span;
                if(oc+1<tc&&toks[oc+1].tag==TOK_WORD&&toks[oc+1].as.sym==S_EFFECT){if(ec>0&&stack[sp-1].tag==VAL_SYM){sp--;ec--;}j=oc+1;break;}}
            build_tuple(toks,j+1,bc,tc,env,run>0); stack[sp-1].loc=LOC_PACK(tt->fid,tt->line,tt->col); stack[sp-1].flags|=VF_LIST; ec++; j=bc; break;
        }
        case TOK_LBRACE:{
            int bc=(j+toks[j].span);
            if(bc+1<tc&&toks[bc+1].tag==TOK_WORD&&toks[bc+1].as.sym==S_IF){
                build_tuple(toks,j+1,bc,tc,env,run?2:0); stack[sp-1].loc=LOC_PACK(tt->fid,tt->line,tt->col); stack[sp-1].flags|=VF_COND; ec++; j=bc; break; }
            if(!(bc+1<tc&&toks[bc+1].tag==TOK_WORD&&toks[bc+1].as.sym==S_CASE)){
                build_tuple(toks,j+1,bc,tc,env,run>0); stack[sp-1].loc=LOC_PACK(tt->fid,tt->line,tt->col); stack[sp-1].flags|=VF_REC; ec++; j=bc; break; }
            /* `{clauses} case` is built once, when the program is read, so case runs its clauses from this body */
            int lb=sp; eval(toks+j+1,bc-j-1,env,run?2:0); int ts=sp-lb,nf=0,p=sp;
            while(p>lb){p-=val_slots(stack[p-1])+1;nf++;}
            spush(with_tok(val_compound(VAL_RECORD,nf,ts+1),tt));
            /* --profile pushes this record as a value for the case primitive, so a copy counts its strings */
            for(int i=lb;i<sp-1;i++) if(stack[i].tag==VAL_PACK){ stack[sp-1].flags|=VF_PACK; break; }
            ec++; j=bc; break;
        }
        default: break;
        }
    }
    Value hdr=val_compound(VAL_TUPLE,ec,sp-eb+1); if(ft) hdr.loc=LOC_PACK(ft->fid,ft->line,ft->col);
    if(binds) hdr.flags|=VF_BINDS;
    for(int i=eb;i<sp;i++) if(stack[i].tag==VAL_PACK){ hdr.flags|=VF_PACK; break; }
    if(sp-eb!=ec){
        if(body_starts_n>0xFFFFFF) die("build: this process has built %d bodies, the most a tuple header's 24-bit index can name. Restart the shell, which keeps every line's bodies, or split the program.", 0xFFFFFF);
        if(body_starts_n==body_starts_cap){ int **g=realloc(body_starts,(size_t)body_starts_cap*2*sizeof *body_starts);
            if(!g) die("build: out of memory growing the body table to %d entries (%zu bytes)", body_starts_cap*2, (size_t)body_starts_cap*2*sizeof *g);
            body_starts=g; body_starts_cap*=2; }
        int *st=malloc((size_t)(ec+1)*sizeof *st); if(!st) die("build: out of memory for the element starts of a %d-element body (%zu bytes)", ec, (size_t)(ec+1)*sizeof *st);
        fill_starts(st,&stack[eb],sp-eb+1,ec);
        body_starts[body_starts_n]=st; hdr.flags|=(uint32_t)body_starts_n++<<8;
    }
    spush(hdr); stack[sp-1].as.compound.env=env;
}
static void eval(Token *toks, int count, Frame *env, int run) {
    int base=sp; build_tuple(toks,0,count,count,env,run);
    int s=val_slots(stack[sp-1]); Value *body=xalloc((size_t)s*sizeof(Value),"the program body");
    VCPY(body,&stack[base],s); sp=base; eval_run(body,s,env);
    /* the body lets go of its string literals */
    for(int i=0;i<s;i++) if(body[i].tag==VAL_PACK) pack_drop(PACK(body[i]));
    free(body);
}
static void prim_millis(Frame *e){(void)e;struct timespec ts;clock_gettime(CLOCK_MONOTONIC,&ts);spush(val_int((int64_t)(ts.tv_sec*1000+ts.tv_nsec/1000000)));}
/* Local wall clock in Varvara's Datetime port order: year month(0-11) day hour
   minute second dotw doty isdst. Unknown isdst reads as 0. */
static void prim_datetime(Frame *e){
    (void)e; time_t t=time(NULL); struct tm lt;
    if(t==(time_t)-1) die("datetime: the system clock is unreadable -- time() returned -1.");
    if(!localtime_r(&t,&lt))
        die("datetime: localtime_r rejected the system clock (epoch %lld).\n"
            "  The TZ environment variable may name a timezone that does not exist.",(long long)t);
    int64_t f[9]={lt.tm_year+1900,lt.tm_mon,lt.tm_mday,lt.tm_hour,lt.tm_min,
                  lt.tm_sec,lt.tm_wday,lt.tm_yday,lt.tm_isdst>0};
    for(int i=0;i<9;i++) spush(val_int(f[i]));
    spush(val_compound(VAL_LIST,9,10)); pack_top();
}
/* A civil date's fields at midnight UTC, in datetime's order. timegm
   normalizes month and day, so a calendar needs no date arithmetic of its own.
   macOS's timegm refuses years before 1900 and glibc's does not, so every
   result outside 1900-9999 is an error. The input bound keeps each field
   inside struct tm's int. */
static void prim_calendar(Frame *e){
    (void)e; int64_t d=pop_int(),m=pop_int(),y=pop_int();
    if(y<-10000000||y>10000000||m<-10000000||m>10000000||d<-10000000||d>10000000)
        die("calendar: expected a year, month and day each within -10000000 to 10000000, got %lld %lld %lld.",(long long)y,(long long)m,(long long)d);
    struct tm in={0},out; in.tm_year=(int)(y-1900); in.tm_mon=(int)m; in.tm_mday=(int)d;
    time_t t=timegm(&in);
    if(t==(time_t)-1||!gmtime_r(&t,&out)||out.tm_year<0||out.tm_year>8099)
        die("calendar: %lld %lld %lld falls outside the years 1900 to 9999.\n"
            "  macOS counts no year before 1900, so no platform does. Pass a date inside that range.",(long long)y,(long long)m,(long long)d);
    int64_t f[9]={(int64_t)out.tm_year+1900,out.tm_mon,out.tm_mday,0,0,0,out.tm_wday,out.tm_yday,0};
    for(int i=0;i<9;i++) spush(val_int(f[i]));
    spush(val_compound(VAL_LIST,9,10)); pack_top();
}
/* NOTE: A primitive stays in C when slap cannot write it exactly, or only at a cost that grows with the data. `over` is
   `(dup) dip swap`, but that moves the whole top value twice, and it slowed mp3.slap and Euler 23 and 34 by 3 to 4%.
   `filter` as a fold would let its body reach the kept list, which its sealed stack rest forbids. `zip` and `reverse`
   on a list of records, and `str-split`, would turn O(n) into O(n^2). Alternative: move those too. It costs that time. */
static const char *PRELUDE =
    "((swap) dip swap) 'rot let\n"
    "(0 eq swap 0 eq bor 0 eq) 'and let\n"
    "(bor 0 eq 0 eq) 'or let\n"
    "(() (\"assertion failed: expected a nonzero int, got 0\" fail) if) 'assert let\n"
    "(swap drop) 'nip let\n"
    "(0 eq) 'not let\n"
    "(eq not) 'neq let\n"
    "(swap lt) 'gt let\n"
    "(lt not) 'ge let\n"
    "(swap lt not) 'le let\n"
    "(1 plus) 'inc let\n"
    "(0 swap sub) 'neg let\n"
    "(over over lt (nip) (drop) if) 'max let\n"
    "(over over lt (drop) (nip) if) 'min let\n"
    "(dup 0 lt (neg) () if) 'abs let\n"
    "('f let (dup 0 gt) (1 sub (f apply) dip) while drop) 'repeat let\n"
    "(dup mul) 'sqr let\n"
    "(0 get must) 'first let\n"
    "(dup len 1 sub get must) 'last let\n"
    "(0 (plus) fold) 'sum let\n"
    "(index-of {'ok (drop 1) 'no (drop 0)} case) 'member let\n"
    "([] rot push swap push) 'couple let\n"
    "([] (cat) fold) 'flatten let\n"
    "(0.0 swap fsub) 'fneg let\n"
    "(dup 0.0 flt (fneg) () if) 'fabs let\n"
    "(swap flt) 'fgt let\n"
    "(dup 0 lt (drop -1) (dup 0 eq (drop 0) (drop 1) if) if) 'sign let\n"
    "(rot swap min max) 'clamp let\n"
    "('ok tag) 'ok let\n"
    "('no tag) 'no let\n"
    "(() no) 'none let\n"
    "('body let {'ok (body apply) 'no (no)} case) 'then let\n"
    "('fb let {'ok () 'no (drop fb)} case) 'default let\n"
    "(over over div rot rot mod swap) 'divmod let\n"
    "(-1 bxor) 'bnot let\n"
    "(dict-entries ('key at) each) 'dict-keys let\n"
    "('wr-m let wr-m mod dup 0 eq not over 0 lt wr-m 0 lt eq not and (wr-m plus) () if) 'wrap let\n"
    "([] ('dd-x let dup dd-x member (dd-x drop) (dd-x push) if) fold) 'dedup let\n"
    "3.14159265358979323846 'pi let\n"
    "6.28318530717958647692 'tau let\n"
    /* types are values: a signature's two lists hold them, and the checker reads those without running them */
    "(0 'int tag) 'int let\n"
    "(0 'float tag) 'float let\n"
    "(0 'sym tag) 'sym let\n"
    "(0 'str tag) 'str let\n"
    "(0 'socket tag) 'socket let\n"
    "('var tag) 'var let\n"
    "('copy tag) 'copy let\n"
    "('rest tag) 'rest let\n"
    "('sealed tag) 'sealed let\n"
    "(couple 'fn tag) 'fn let\n"
    "('rec tag) 'rec let\n"
    "('either tag) 'either let\n"
    "('as-name let 'as-type let {'name as-name 'type as-type} 'as tag) 'as let\n"
    "(255 band) 'byte-mask let\n"
    "('b let 0 8 range (7 swap sub b swap shr 1 band) each) 'byte-bits let\n"
    "(0 (swap 1 shl bor) fold) 'bits-byte let\n"
    "('n let n 1 lt (n \"chunks: the size must be at least 1\" fail) () if [] swap (dup len 0 eq not) (dup n take-n swap (push) dip n drop-n) while drop) 'chunks let\n"

;
/* ---- SDL ---- */
#ifdef SLAP_SDL
#include <SDL.h>
#include <SDL_syswm.h>
#ifdef __APPLE__
#include <objc/message.h>
#endif
static uint8_t *canvas=NULL,*rgb=NULL; static int canvas_w=-1,canvas_h=-1;
static SDL_Window *sdl_window=NULL; static SDL_Renderer *sdl_renderer=NULL; static SDL_Texture *sdl_texture=NULL;
static struct{uint32_t event_sym;Value *handler_body;int handler_slots;} event_handlers[MAX_HANDLERS];
static int handler_count=0;
static Value *render_body=NULL; static int render_slots=0;
static uint8_t gray_lut[4]={0,85,170,255};
/* A window size of 0 in either axis keeps a 0-pixel canvas: pixel and fill-rect clip against it. */
static void canvas_alloc(int w,int h) {
    free(canvas);free(rgb);canvas=rgb=NULL; if(sdl_texture){SDL_DestroyTexture(sdl_texture);sdl_texture=NULL;}
    if(w<=0||h<=0){canvas_w=canvas_h=0;return;}
    size_t n=(size_t)w*(size_t)h;
    canvas=calloc(n,1); rgb=malloc(n*3);
    if(!canvas||!rgb) die("canvas: out of memory for a %dx%d canvas (%zu bytes)",w,h,n*4);
    canvas_w=w; canvas_h=h;
    if(sdl_renderer){
        sdl_texture=SDL_CreateTexture(sdl_renderer,SDL_PIXELFORMAT_RGB24,SDL_TEXTUREACCESS_STREAMING,w,h);
        if(!sdl_texture) die("SDL_CreateTexture: %dx%d canvas: %s",w,h,SDL_GetError());
    }
}
static void sdl_init(void) {
    if(sdl_window) return;
    if(SDL_Init(SDL_INIT_VIDEO)<0) die("SDL_Init: %s",SDL_GetError());
    SDL_Rect ub; if(SDL_GetDisplayUsableBounds(0,&ub)<0) die("SDL_GetDisplayUsableBounds: %s",SDL_GetError());
    sdl_window=SDL_CreateWindow("slap",ub.x,ub.y,ub.w,ub.h,SDL_WINDOW_BORDERLESS|SDL_WINDOW_RESIZABLE);
    if(!sdl_window) die("SDL_CreateWindow: %s",SDL_GetError());
    /* SDL2 starts text input on desktop, but sdl2-compat over SDL3 does not. */
    SDL_StartTextInput();
#ifdef __APPLE__
    SDL_SysWMinfo wminfo; SDL_VERSION(&wminfo.version);
    if(SDL_GetWindowWMInfo(sdl_window,&wminfo)){
        id nsw=(id)wminfo.info.cocoa.window;
        ((void(*)(id,SEL,BOOL))objc_msgSend)(nsw,sel_getUid("setHasShadow:"),NO);
    }
#endif
    sdl_renderer=SDL_CreateRenderer(sdl_window,-1,SDL_RENDERER_ACCELERATED);
    if(!sdl_renderer) die("SDL_CreateRenderer: %s",SDL_GetError());
    int w,h; SDL_GetWindowSize(sdl_window,&w,&h); canvas_alloc(w,h);
}
static void sdl_present(void) {
    SDL_RenderClear(sdl_renderer);
    if(sdl_texture){
        for(int i=0;i<canvas_w*canvas_h;i++){uint8_t g=gray_lut[canvas[i]&3];rgb[i*3]=rgb[i*3+1]=rgb[i*3+2]=g;}
        SDL_UpdateTexture(sdl_texture,NULL,rgb,canvas_w*3);SDL_RenderCopy(sdl_renderer,sdl_texture,NULL,NULL);}
    SDL_RenderPresent(sdl_renderer);
}
static int64_t pop_color(const char *word){int64_t c=pop_int();if(c<0||c>3)die("%s: color %lld is not 0-3",word,(long long)c);return c;}
static void canvas_need(const char *w){if(canvas_w<0)die("%s: no canvas yet; the canvas exists once show starts, so draw in show's render body or in a handler",w);}
static void prim_clear(Frame *e){(void)e;int c=(int)pop_color("clear");canvas_need("clear");if(canvas)memset(canvas,c,(size_t)canvas_w*(size_t)canvas_h);}
static void prim_pixel(Frame *e){(void)e;int64_t color=pop_color("pixel"),y=pop_int(),x=pop_int();canvas_need("pixel");if(x>=0&&x<canvas_w&&y>=0&&y<canvas_h)canvas[y*canvas_w+x]=(uint8_t)color;}
/* Clipped in int64 before it draws, so a rect far off the canvas costs nothing. w and h are positive
   there, so x+w and y+h can only overflow upward. */
static void prim_fill_rect(Frame *e){(void)e;int64_t c=pop_color("fill-rect"),h=pop_int(),w=pop_int(),y=pop_int(),x=pop_int(),xe,ye;
    canvas_need("fill-rect");
    if(w<=0||h<=0) return;
    if(__builtin_add_overflow(x,w,&xe)) xe=INT64_MAX;
    if(__builtin_add_overflow(y,h,&ye)) ye=INT64_MAX;
    int64_t x0=x<0?0:x, x1=xe<canvas_w?xe:canvas_w, y0=y<0?0:y, y1=ye<canvas_h?ye:canvas_h;
    for(int64_t r=y0;r<y1&&x0<x1;r++) memset(&canvas[r*canvas_w+x0],(int)c,(size_t)(x1-x0));}
static uint32_t sym_tick,sym_keydown,sym_keyup,sym_text,sym_mousedown,sym_mouseup,sym_mousemove,sym_resize;
static void prim_on(Frame *e) {
    (void)e; uint32_t ev=pop_sym(); Value fn_top=speek();
    int fn_s=val_slots(fn_top);
    Value *hb=malloc((size_t)fn_s*sizeof(Value)); if(!hb) die("on: out of memory"); VCPY(hb,&stack[sp-fn_s],fn_s); event_handlers[handler_count].handler_body=hb;
    event_handlers[handler_count].handler_slots=fn_s; sp-=fn_s;
    event_handlers[handler_count].event_sym=ev; handler_count++;
}
/* REVIEW: play replaces what the speakers play; an empty 'pcm stops them, whatever its 'rate. A rate
   other than the open device's reopens it, and SDL converts to the hardware's rate. Alternative: play appends, as
   SDL_QueueAudio does, which plays tracks without a gap. It costs a word to stop, and an app that
   feeds chunks copies the bound pcm on each feed. */
static SDL_AudioDeviceID audio_dev=0; static int64_t audio_rate=0;
static void prim_play(Frame *e) {
    (void)e; Value top=speek(); int s=val_slots(top),len=(int)top.as.compound.len,base=sp-s;
    ElemRef r=record_field(&stack[base],s,len,sym_intern("rate")); int64_t rate=stack[base+r.base].as.i;
    ElemRef pr=record_field(&stack[base],s,len,sym_intern("pcm")); Value pv=stack[base+pr.base+pr.slots-1];
    Pack *pp=pv.tag==VAL_PACK?PACK(pv):NULL; int n=pp?pp->len:0;
    /* SDL takes rates far outside this, but no audio file holds one. */
    if(n&&(rate<8000||rate>384000)) die("play: the rate is %lld Hz; expected 8000 to 384000",(long long)rate);
    if(n%4) die("play: the pcm holds %d bytes, which is not a whole number of frames; a frame is 4 bytes, a 16-bit left then right sample",n);
    unsigned char *pcm=NULL;
    if(n&&pp->kind!=PK_BYTE){pcm=malloc((size_t)n); if(!pcm) die("play: out of memory for %d bytes",n);
        for(int i=0;i<n;i++){int64_t c=pp->w[i];
            if(c<0||c>255){free(pcm); die("play: byte %d of the pcm is %lld, outside 0-255",i,(long long)c);} pcm[i]=(unsigned char)c;}}
    if(headless_mode) ;
    else if(!n){if(audio_dev) SDL_ClearQueuedAudio(audio_dev);}
    else {
        if(audio_dev&&audio_rate!=rate){SDL_CloseAudioDevice(audio_dev);audio_dev=0;}
        if(!audio_dev){
            if(!SDL_WasInit(SDL_INIT_AUDIO)&&SDL_InitSubSystem(SDL_INIT_AUDIO)<0) die("play: SDL_InitSubSystem(SDL_INIT_AUDIO): %s",SDL_GetError());
            SDL_AudioSpec want={0}; want.freq=(int)rate; want.format=AUDIO_S16LSB; want.channels=2; want.samples=2048;
            if(!(audio_dev=SDL_OpenAudioDevice(NULL,0,&want,NULL,0))) die("play: no audio output at %lld Hz: %s",(long long)rate,SDL_GetError());
            audio_rate=rate; SDL_PauseAudioDevice(audio_dev,0);}
        if(SDL_QueueAudio(audio_dev,pcm?pcm:PACK_B(pp),(Uint32)n)<0) die("play: SDL_QueueAudio of %d bytes: %s",n,SDL_GetError());}
    free(pcm); deep_free_values(&stack[base],s); sp=base;
}
/* Bytes play has not yet handed to the device: 0 before the first play, and always 0 headless. The
   device's own buffer, 2048 frames, counts as played, so a place taken from it runs up to 46 ms
   ahead of the sound at 44.1 kHz. */
static void prim_queued(Frame *e){(void)e; spush(val_int(audio_dev?(int64_t)SDL_GetQueuedAudioSize(audio_dev):0));}
static void run_handlers(uint32_t ev,int n,int64_t a,int64_t b,Frame *env){for(int k=0;k<handler_count;k++)if(event_handlers[k].event_sym==ev){if(n>0)spush(val_int(a));if(n>1)spush(val_int(b));eval_body(event_handlers[k].handler_body,event_handlers[k].handler_slots,env);}}
static void show_dispatch_event(SDL_Event *ev, Frame *env) {
    if(ev->type==SDL_WINDOWEVENT&&ev->window.event==SDL_WINDOWEVENT_SIZE_CHANGED){
        int w,h; SDL_GetWindowSize(sdl_window,&w,&h);
        if(w!=canvas_w||h!=canvas_h){canvas_alloc(w,h);run_handlers(sym_resize,2,w,h,env);}
        return;}
    if(ev->type==SDL_KEYDOWN||ev->type==SDL_KEYUP) run_handlers(ev->type==SDL_KEYDOWN?sym_keydown:sym_keyup,1,ev->key.keysym.sym,0,env);
    /* SDL gives typed text as UTF-8 with the keyboard layout and shift applied, which keycodes lack. */
    if(ev->type==SDL_TEXTINPUT)for(int h=0;h<handler_count;h++)if(event_handlers[h].event_sym==sym_text){push_c_string(ev->text.text);eval_body(event_handlers[h].handler_body,event_handlers[h].handler_slots,env);}
    if(ev->type==SDL_MOUSEBUTTONDOWN||ev->type==SDL_MOUSEBUTTONUP||ev->type==SDL_MOUSEMOTION){
        /* the event's own point: SDL_GetMouseState is already past the events still queued */
        int motion=ev->type==SDL_MOUSEMOTION, sx=motion?ev->motion.x:ev->button.x, sy=motion?ev->motion.y:ev->button.y;
        run_handlers(ev->type==SDL_MOUSEBUTTONDOWN?sym_mousedown:ev->type==SDL_MOUSEBUTTONUP?sym_mouseup:sym_mousemove,2,sx,sy,env);}
}
static void show_tick_render(int64_t frame, Frame *env) {
    run_handlers(sym_tick,1,frame,0,env);
    if(render_slots>0){int ms=val_slots(stack[sp-1]);stack_room(ms,"show");deep_copy_values(&stack[sp],&stack[sp-ms],ms);sp+=ms;eval_body(render_body,render_slots,env);}
    sdl_present();
}
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
static Frame *show_env=NULL; static int64_t show_frame=0;
static void show_one_frame(void) {
    SDL_Event ev;
    while(SDL_PollEvent(&ev)){
        if(ev.type==SDL_QUIT){emscripten_cancel_main_loop();return;}
        show_dispatch_event(&ev,show_env);
    }
    show_tick_render(show_frame++, show_env);
}
#endif
static void prim_show(Frame *env) {
    Value fn_top=speek();
    render_slots=val_slots(fn_top); render_body=malloc((size_t)render_slots*sizeof(Value)); if(!render_body) die("show: out of memory");
    VCPY(render_body,&stack[sp-render_slots],render_slots); sp-=render_slots;
    sym_tick=sym_intern("tick");sym_keydown=sym_intern("keydown");sym_keyup=sym_intern("keyup");sym_text=sym_intern("text");sym_mousedown=sym_intern("mousedown");sym_mouseup=sym_intern("mouseup");sym_mousemove=sym_intern("mousemove");sym_resize=sym_intern("resize");
    if(headless_mode){
        canvas_alloc(640,480); run_handlers(sym_resize,2,640,480,env);
        for(int64_t frame=0;;frame++){show_tick_render(frame,env);SDL_Delay(16);}
    }
    sdl_init();
#ifdef __EMSCRIPTEN__
    show_env=env; show_frame=0; run_handlers(sym_resize,2,canvas_w,canvas_h,env);
    emscripten_set_main_loop(show_one_frame,0,1);
#else
    int64_t frame=0; int running=1; run_handlers(sym_resize,2,canvas_w,canvas_h,env);
    while(running){
        SDL_Event ev;
        while(SDL_PollEvent(&ev)){
            if(ev.type==SDL_QUIT){running=0;break;}
            show_dispatch_event(&ev,env);
        }
        show_tick_render(frame++, env);
        SDL_Delay(16);
    }
    SDL_DestroyTexture(sdl_texture);SDL_DestroyRenderer(sdl_renderer);SDL_DestroyWindow(sdl_window);SDL_Quit();exit(0);
#endif
}
#endif
static char *pop_string_path(const char *who, int *len) {
    unsigned char *raw = pop_byte_list_buf(who, len);
    char *buf = realloc(raw, *len + 1); if (!buf) die("%s: out of memory for a %d-byte path", who, *len);
    buf[*len] = '\0'; return buf;
}
/* A failed read, write or ls gives "path: reason" no, with every byte of the path. */
static void push_path_fail(const char *path, int len, const char *reason) {
    size_t rl = strlen(reason), n = (size_t)len + 2 + rl;
    unsigned char *m = xalloc(n, "a path error");
    memcpy(m, path, (size_t)len); memcpy(m + len, ": ", 2); memcpy(m + len + 2, reason, rl);
    push_byte_list(m, n); free(m); push_no();
}
/* A C string stops at a NUL, so a path with one cannot name a file. */
static char *pop_path(const char *who, int *len) {
    char *path = pop_string_path(who, len); if (!memchr(path, 0, *len)) return path;
    push_path_fail(path, *len, "contains a NUL byte"); free(path); return NULL;
}
static void prim_read(Frame *e) {
    (void)e; int plen;char *path=pop_path("read",&plen); if(!path) return;
    FILE *f=fopen(path,"rb");
    if(!f) { push_path_fail(path,plen,strerror(errno)); free(path); return; }
    struct stat st;
    if(!fstat(fileno(f),&st)&&S_ISREG(st.st_mode)&&st.st_size>READ_MAX) die("read: %s holds more than %d bytes, the most read returns. Split the file into smaller files.", path, READ_MAX);
    size_t n=0,cap=65536,got; unsigned char *buf=malloc(cap); errno=0;
    while(buf&&(got=fread(buf+n,1,cap-n,f))>0){ n+=got;
        if(n>READ_MAX) die("read: %s holds more than %d bytes, the most read returns. Split the file into smaller files.", path, READ_MAX);
        /* a pipe or device has no size to check first, so the buffer stops one byte past the cap */
        if(n==cap){ cap=cap>READ_MAX/2?READ_MAX+1:cap*2; buf=realloc(buf,cap); } }
    if(!buf) die("read: out of memory reading %s", path);
    int bad=ferror(f), er=errno; fclose(f);
    if(bad) { free(buf); push_path_fail(path,plen,er?strerror(er):"the read did not finish"); free(path); return; }
    push_byte_list(buf,n);free(buf);free(path); push_ok();
}
/* render-midi plays a decoded MIDI file through SoundFonts. midi.slap reads the file into
   {'division 'events}: 10 bytes an event, tick (4) status channel a (3) b, big-endian. Each part names the font for one
   channel, so a work can put its strings and its organ on different fonts. The MIDI's own bank and
   program changes pick each preset; a preset the font lacks is a refusal, not a fallback. The audio
   is the record the decoders give: 44.1 kHz 16-bit stereo.
   REVIEW: midi.slap parses MIDI, not TinySoundFont's tml.h. tml.h turned a gap of 2^20 ticks or more
   into none, kept the start of a cut track without a word, and timed events as NaN for a division
   of 0. Alternative: patch tml.h. It costs three patches to a parser we did not write, and midi.slap
   is needed anyway to read and write each track's font. */
#define MIDI_RATE 44100
/* Past this many notes at once tsf steals the oldest voice; an organ plenum peaks near 120. */
#define MIDI_VOICES 256
/* After the last event, rendering goes on until a block is silent with every voice released, or this
   long. tsf counts a voice whose release has faded below hearing as active, so its voice count
   cannot say when to stop; and an attack starts silent, so silence alone cannot either. */
#define MIDI_TAIL_MS 10000
/* Each render is scaled so its loudest sample sits at this level, in dB relative to full scale. The
   voices of a loud chord sum past full scale. The scale keeps every dynamic the file
   writes, and a quiet work plays as loud as a loud one. Alternative: a compressor. It evens out loud
   and soft inside a work too, but flattens the pp to ff a score asks for, and needs a threshold, a
   ratio, an attack and a release to tune. */
#define MIDI_PEAK_DB (-1)
/* The tempo before a file's first tempo event, in microseconds a quarter note: 120 bpm. */
#define MIDI_TEMPO 500000
/* The longest audio a string holds, in microseconds, less the tail. */
#define MIDI_MAX_US ((int64_t)(PACK_MAX / 4) * 1000000 / MIDI_RATE - (int64_t)MIDI_TAIL_MS * 1000)
typedef struct { int64_t tick, frame; int seq, status, ch, a, b; } MidiEvent;
/* At one tick, a later track may hold the program change for an earlier track's note, so control,
   program, pitch bend and tempo events come first, then notes in the order they came. Notes keep
   that order because a track may end a note at the tick it starts it; sorting its note off first
   left it sounding forever. */
static int midi_rank(const MidiEvent *m) { return m->status == 128 || m->status == 144; }
static int midi_order(const void *x, const void *y) {
    const MidiEvent *p = x, *q = y;
    if (p->tick != q->tick) return p->tick < q->tick ? -1 : 1;
    if (midi_rank(p) != midi_rank(q)) return midi_rank(p) - midi_rank(q);
    return p->seq - q->seq;
}
/* The preset at a channel's bank, or -1. tsf's own lookup falls back to bank 0, and on channel 9 to
   drum kit 0; this one does not. Channel 9 is GM's drum channel, whose kits SF2 keeps in bank 128. */
static int midi_preset(tsf *f, int ch, int program) {
    int bank = tsf_channel_get_preset_bank(f, ch);
    return tsf_get_presetindex(f, ch == 9 ? 128 | bank : bank, program);
}
/* Whether a preset holds a sample for a key. tsf_note_on plays nothing for a key outside every
   region, and says so to no one: the part is on an instrument that cannot play it.
   REVIEW: a key the preset covers, at a velocity no region takes, plays nothing, as the font
   defines; MuseScore_General's piano starts above velocity 2, and 8 of 150 library files hold such
   ghost notes. Alternative: refuse those too. It costs those 8 works, for notes meant inaudible. */
static int midi_sounds(tsf *f, int preset, int key) {
    struct tsf_preset *p = &f->presets[preset];
    for (int i = 0; i < p->regionNum; i++) if (key >= p->regions[i].lokey && key <= p->regions[i].hikey) return 1;
    return 0;
}
/* Whether a voice still sounds a note: started, and its envelope not yet in release. */
static int midi_held(tsf *f) {
    for (int i = 0; i < f->voiceNum; i++) if (f->voices[i].playingPreset != -1 && f->voices[i].ampenv.segment < TSF_SEGMENT_RELEASE) return 1;
    return 0;
}
static void midi_clock(char *out, size_t cap, int64_t frame) { int64_t sec = frame / MIDI_RATE; snprintf(out, cap, "%lld:%02lld", (long long)(sec / 60), (long long)(sec % 60)); }
static void prim_render_midi(Frame *e) {
    (void)e; Value top = speek(); int ps = val_slots(top), plen = (int)top.as.compound.len, pbase = sp - ps;
    /* The events come from midi.slap or the program itself, never from a file unread: a bad one is a
       bug in that code, so it dies rather than giving 'no. They are checked in place, before
       anything is allocated, since the shell goes on after a death. */
    Value mtop = stack[pbase - 1]; int ms = val_slots(mtop), mlen = (int)mtop.as.compound.len, mbase = pbase - ms;
    ElemRef dr = record_field(&stack[mbase], ms, mlen, sym_intern("division")); int64_t division = stack[mbase + dr.base].as.i;
    ElemRef er = record_field(&stack[mbase], ms, mlen, sym_intern("events"));
    Value eh = stack[mbase + er.base]; Pack *ev = eh.tag == VAL_PACK ? PACK(eh) : NULL; int en = ev ? ev->len : 0;
    if (division < 1 || division > 32767) die("render-midi: the division is %lld; expected 1 to 32767 ticks a quarter note", (long long)division);
    if (en % 10) die("render-midi: 'events holds %d bytes; expected 10 an event: tick (4) status channel a (3) b", en);
    int n = en / 10;
#define EVENT_FIELDS(i, f) do { int64_t by[10]; \
        for (int k = 0; k < 10; k++) by[k] = pack_int(ev, (int64_t)(i)*10+k); \
        for (int k = 0; k < 10; k++) if (by[k] < 0 || by[k] > 255) die("render-midi: byte %d of event %d is %lld, outside 0-255", k, (i), (long long)by[k]); \
        f[0] = by[0] << 24 | by[1] << 16 | by[2] << 8 | by[3]; f[1] = by[4]; f[2] = by[5]; f[3] = by[6] << 16 | by[7] << 8 | by[8]; f[4] = by[9]; } while (0)
    for (int i = 0; i < n; i++) {
        int64_t f[5]; EVENT_FIELDS(i, f);
        int64_t st = f[1], amax = st == 224 ? 16383 : st == 81 ? 16777215 : 127, bmax = st == 192 || st == 224 || st == 81 ? 0 : 127;
        if ((st != 128 && st != 144 && st != 176 && st != 192 && st != 224 && st != 81)
            || f[2] > (st == 81 ? 0 : 15) || f[3] < (st == 81 ? 1 : 0) || f[3] > amax || f[4] > bmax)
            die("render-midi: event %d is tick %lld status %lld channel %lld a %lld b %lld; expected status 128, 144 or 176 with a channel and two values under 128, 192 with a channel and a program, 224 with a channel and 0-16383, or 81 with channel 0 and a tempo of 1 to 2^24-1, and b 0 where it has no second value",
                i, (long long)f[0], (long long)f[1], (long long)f[2], (long long)f[3], (long long)f[4]);
    }
    char *font_of[16] = {0}, why[512] = ""; uint32_t k_channel = sym_intern("channel"), k_font = sym_intern("font");
    for (int i = 0; i < plen && !why[0]; i++) {
        ElemRef r = compound_elem(&stack[pbase], ps, plen, i); Value *rec = &stack[pbase + r.base];
        int rl = (int)rec[r.slots-1].as.compound.len;
        ElemRef c = record_field(rec, r.slots, rl, k_channel); int64_t ch = rec[c.base].as.i;
        ElemRef fo = record_field(rec, r.slots, rl, k_font);
        if (ch < 0 || ch > 15) snprintf(why, sizeof why, "part %d names channel %lld; a channel is 0 to 15", i, (long long)ch);
        else if (font_of[ch]) snprintf(why, sizeof why, "channel %lld is named by two parts", (long long)ch);
        else { int fl; stack_room(fo.slots, "render-midi"); deep_copy_values(&stack[sp], &rec[fo.base], fo.slots); sp += fo.slots;
            font_of[ch] = pop_string_path("render-midi", &fl);
            if ((int)strlen(font_of[ch]) != fl) snprintf(why, sizeof why, "channel %lld's font path contains a NUL byte", (long long)ch); }
    }
    MidiEvent *me = malloc(n ? (size_t)n * sizeof *me : 1); if (!me) die("render-midi: out of memory for %d events", n);
    for (int i = 0; i < n; i++) { int64_t f[5]; EVENT_FIELDS(i, f); me[i] = (MidiEvent){f[0], 0, i, (int)f[1], (int)f[2], (int)f[3], (int)f[4]}; }
#undef EVENT_FIELDS
    deep_free_values(&stack[mbase], ms + ps); sp = mbase;
    /* Tracks arrive one after another; the sort interleaves them. Then each tick becomes a time
       through the tempos before it. */
    qsort(me, (size_t)n, sizeof *me, midi_order);
    int64_t tempo = MIDI_TEMPO, base_tick = 0, base_us = 0, end_frame = 0; int notes = 0;
    for (int i = 0; i < n && !why[0]; i++) {
        int64_t us = base_us + (me[i].tick - base_tick) * tempo / division;
        if (us > MIDI_MAX_US) { char at[32]; midi_clock(at, sizeof at, MIDI_MAX_US / 1000000 * MIDI_RATE);
            snprintf(why, sizeof why, "lasts past %s, the most audio a string holds", at); break; }
        me[i].frame = end_frame = us * MIDI_RATE / 1000000;
        if (me[i].status == 81) { base_us = us; base_tick = me[i].tick; tempo = me[i].a; }
        if (me[i].status == 144 && me[i].b) notes++;
    }
    if (!why[0] && !notes) snprintf(why, sizeof why, "holds no notes");
    tsf *fonts[16] = {0}, *tsf_of[16] = {0}; int nfonts = 0; Pack *p = NULL;
    for (int ch = 0; ch < 16 && !why[0]; ch++) {
        if (!font_of[ch]) continue;
        if (!font_of[ch][0]) { snprintf(why, sizeof why, "channel %d names an empty font path", ch); break; }
        for (int c = 0; c < ch; c++) if (font_of[c] && !strcmp(font_of[c], font_of[ch])) tsf_of[ch] = tsf_of[c];
        if (tsf_of[ch]) continue;
        FILE *f = fopen(font_of[ch], "rb");
        if (!f) { snprintf(why, sizeof why, "%s: %s", font_of[ch], strerror(errno)); break; }
        fclose(f);
        if (!(tsf_of[ch] = fonts[nfonts] = tsf_load_filename(font_of[ch]))) { snprintf(why, sizeof why, "%s: not a SoundFont", font_of[ch]); break; }
        nfonts++; tsf_set_output(tsf_of[ch], TSF_STEREO_INTERLEAVED, MIDI_RATE, 0.0f); tsf_set_max_voices(tsf_of[ch], MIDI_VOICES);
    }
    /* GM starts each channel on preset 0, and channel 9 on drum kit 0. A font without one leaves the
       channel unset until its first program change. */
    int ready[16] = {0};
    for (int ch = 0; ch < 16 && !why[0]; ch++) if (tsf_of[ch]) { int i = midi_preset(tsf_of[ch], ch, 0);
        if ((ready[ch] = i >= 0)) tsf_channel_set_presetindex(tsf_of[ch], ch, i); }
    /* The buffer holds whole 64-frame blocks, since the loop writes one at a time. */
    int64_t cap = (end_frame + (int64_t)MIDI_TAIL_MS * MIDI_RATE / 1000 + 63) / 64 * 64;
    if (!why[0]) {
        /* The floats render into the string's own block, which then shrinks to 16 bits in place:
           sample i's two bytes land below its float's four, so a forward pass reads each float before
           it writes over it. At the limit the block holds 2 GiB, the float audio, and no copy. */
        p = malloc(sizeof(Pack) + (size_t)cap * 8);
        if (!p) die("render-midi: out of memory for %lld frames of audio", (long long)cap);
        p->refs = 1; p->kind = PK_BYTE;
        float *pcm = (float *)p->w, peak = 0; int j = 0; int64_t at = 0;
        for (; !why[0]; at += 64) {
            if (at == cap) { char last[32]; midi_clock(last, sizeof last, end_frame);
                snprintf(why, sizeof why, "notes still sound %d s after the last event at %s: a note on lacks its note off, or the sustain pedal stays down", MIDI_TAIL_MS / 1000, last); break; }
            for (; j < n && me[j].frame < at + 64 && !why[0]; j++) {
                MidiEvent *m = &me[j]; tsf *f = tsf_of[m->ch]; char when[32]; midi_clock(when, sizeof when, m->frame);
                if (m->status == 144 && m->b) {
                    if (!f) snprintf(why, sizeof why, "channel %d plays a note at %s, but no part names its font", m->ch, when);
                    else if (!ready[m->ch]) snprintf(why, sizeof why, "channel %d plays a note at %s before any program change, and %s has no preset 0%s", m->ch, when, font_of[m->ch], m->ch == 9 ? " in bank 128" : "");
                    else if (!midi_sounds(f, tsf_channel_get_preset_index(f, m->ch), m->a))
                        snprintf(why, sizeof why, "channel %d plays key %d at %s, but %s's preset %d in bank %d holds no sample for that key",
                                 m->ch, m->a, when, font_of[m->ch], tsf_channel_get_preset_number(f, m->ch), tsf_channel_get_preset_bank(f, m->ch));
                    else if (!tsf_channel_note_on(f, m->ch, m->a, m->b / 127.0f)) die("render-midi: out of memory for a voice at %s", when);
                } else if (!f || m->status == 81) continue;
                else if (m->status == 128 || m->status == 144) tsf_channel_note_off(f, m->ch, m->a);
                else if (m->status == 192) {
                    int i = midi_preset(f, m->ch, m->a), bank = tsf_channel_get_preset_bank(f, m->ch);
                    if ((ready[m->ch] = i >= 0)) tsf_channel_set_presetindex(f, m->ch, i);
                    else snprintf(why, sizeof why, "channel %d asks for preset %d in bank %d at %s, which %s lacks", m->ch, m->a, m->ch == 9 ? 128 | bank : bank, when, font_of[m->ch]);
                }
                else if (m->status == 176) tsf_channel_midi_control(f, m->ch, m->a, m->b);
                else tsf_channel_set_pitchwheel(f, m->ch, m->a);
            }
            float *buf = pcm + at * 2;
            for (int i = 0; i < 64 * 2; i++) buf[i] = 0;
            for (int i = 0; i < nfonts; i++) tsf_render_float(fonts[i], buf, 64, 1);
            float top = 0; for (int i = 0; i < 64 * 2; i++) top = fmaxf(top, fabsf(buf[i]));
            int held = 0; for (int i = 0; i < nfonts; i++) held |= midi_held(fonts[i]);
            /* A block is silent when no sample reaches one step of 16 bits before the gain. */
            if (j == n && top * 32767 < 1 && !held) break;
            peak = fmaxf(peak, top);
        }
        if (!why[0] && peak * 32767 < 1) snprintf(why, sizeof why, "renders only silence: no sample reaches one step of 16 bits. A note's velocity may fall outside every region of its preset, or its channel's volume may be 0");
        if (!why[0]) {
            float gain = powf(10, MIDI_PEAK_DB / 20.0f) / peak * 32767; unsigned char *o = PACK_B(p);
            for (int64_t i = 0; i < at * 2; i++) { int16_t v = (int16_t)lrintf(pcm[i] * gain);
                *o++ = (unsigned char)((uint16_t)v & 255); *o++ = (unsigned char)((uint16_t)v >> 8); }
            p->len = p->cap = (int)(at * 4);
            Pack *q = realloc(p, sizeof(Pack) + (size_t)p->cap); if (q) p = q;
        }
    }
    for (int i = 0; i < nfonts; i++) tsf_close(fonts[i]);
    for (int ch = 0; ch < 16; ch++) free(font_of[ch]);
    free(me);
    if (why[0]) { free(p); push_c_string(why); push_no(); return; }
    int b0 = sp; spush(val_sym(sym_intern("rate"))); spush(val_int(MIDI_RATE)); spush(val_sym(sym_intern("pcm"))); spush(pack_value(p));
    spush(val_compound(VAL_RECORD, 2, sp - b0 + 1)); push_ok();
}
/* Linux's own limit on symlinks met while resolving one path. */
#define LINK_HOPS_MAX 40
/* Read once in main: reading the umask means setting it, which races with SDL's threads. */
static mode_t file_umask;
/* As fopen "wb" writes: in place, so a failure leaves a short file. Returns 0, or -1 with errno set. */
static int write_in_place(const char *path, const unsigned char *buf, int len) {
    FILE *f = fopen(path, "wb"); if (!f) return -1;
    errno = 0; int bad = (int)fwrite(buf, 1, len, f) != len; bad |= fclose(f) != 0;
    /* C does not require fwrite or fclose to set errno */
    if (bad && !errno) errno = EIO;
    return bad ? -1 : 0;
}
/* write replaces a regular file whole: the bytes go to a hidden temp file in its directory, which is
   renamed over it, so a crash, a full disk or a size limit leaves the old file. A symlink resolves to
   its target, so the link stays, and a dangling one creates its target. The replacement keeps the
   mode and group. Where it could not match the old file (another owner, a second hard link, a
   directory the user may not write, a group or mode the filesystem refuses) or the temp path passes
   PATH_MAX, the write goes in place,
   as it does for a device, a FIFO or a directory. Returns 0, or -1 with errno set. */
static int write_atomic(const char *path, const unsigned char *buf, int len) {
    char *target = strdup(path), *tmp = NULL, link[PATH_MAX]; struct stat st; int exists = 1, fd = -1, er = 0;
    if (!target) die("write: out of memory for the path %s", path);
    for (int hops = 0;; hops++) {
        if (lstat(target, &st) < 0) { if (errno != ENOENT) { er = errno; goto fail; } exists = 0; break; }
        if (!S_ISLNK(st.st_mode)) break;
        if (hops == LINK_HOPS_MAX) { er = ELOOP; goto fail; }
        ssize_t n = readlink(target, link, sizeof link - 1);
        if (n < 0 || n == (ssize_t)sizeof link - 1) { er = n < 0 ? errno : ENAMETOOLONG; goto fail; }
        link[n] = 0;
        char *slash = strrchr(target, '/'); size_t dl = link[0] == '/' || !slash ? 0 : (size_t)(slash - target) + 1;
        char *next = malloc(dl + (size_t)n + 1); if (!next) die("write: out of memory resolving the symlink %s", target);
        memcpy(next, target, dl); memcpy(next + dl, link, (size_t)n + 1); free(target); target = next;
    }
    if (exists && (!S_ISREG(st.st_mode) || st.st_nlink > 1 || st.st_uid != geteuid())) goto in_place;
    /* rename needs only the directory's permission: a file the user may not write stays as it is. */
    if (exists && access(target, W_OK)) { er = errno; goto fail; }
    char *slash = strrchr(target, '/'); size_t dl = slash ? (size_t)(slash - target) + 1 : 0;
    if (!(tmp = malloc(dl + 12))) die("write: out of memory for a temp name beside %s", target);
    memcpy(tmp, target, dl); memcpy(tmp + dl, ".slapXXXXXX", 12);
    /* A directory the user may not write, or a temp path past PATH_MAX: in place still works, or gives the reason. */
    if ((fd = mkstemp(tmp)) < 0) { er = errno; free(tmp); tmp = NULL; if (er == EACCES || er == EPERM || er == ENAMETOOLONG) goto in_place; goto fail; }
    if (fchmod(fd, exists ? st.st_mode & 0777 : 0666 & ~file_umask) || (exists && fchown(fd, (uid_t)-1, st.st_gid))) {
        er = errno; if (exists) { close(fd); unlink(tmp); free(tmp); goto in_place; } goto fail; }
    for (int off = 0; off < len; ) { ssize_t w = write(fd, buf + off, (size_t)(len - off)); if (w < 0 && errno != EINTR) { er = errno; goto fail; } if (w > 0) off += (int)w; }
    /* Data first, then the name. On macOS fsync leaves the drive's cache, so a power loss there can still lose the write. */
    if (fsync(fd)) { er = errno; goto fail; }
    int closed = close(fd); fd = -1; if (closed) { er = errno; goto fail; }
    if (rename(tmp, target)) { er = errno; goto fail; }
    free(tmp); free(target); return 0;
in_place:
    free(target);
    return write_in_place(path, buf, len);
fail:
    if (fd >= 0) close(fd);
    if (tmp) unlink(tmp);
    free(tmp); free(target); errno = er; return -1;
}
static void prim_write(Frame *e) {
    (void)e; int len;unsigned char *buf=pop_byte_list_buf("write",&len);int plen;char *path=pop_path("write",&plen); if(!path){free(buf);return;}
    /* Opening /dev/stdout again would skip what print still buffers, and on Linux it truncates a
       file the shell redirected stdout to. Write through the process's own streams instead. */
    FILE *std=strcmp(path,"/dev/stdout")==0?stdout:strcmp(path,"/dev/stderr")==0?stderr:NULL;
    int failed;
    if(std){ if(std==stderr) fflush(stdout); errno=0; failed=(int)fwrite(buf,1,len,std)!=len||fflush(std); if(failed&&!errno) errno=EIO; }
    else failed=write_atomic(path,buf,len)<0;
    if(failed){int er=errno;free(buf);push_path_fail(path,plen,strerror(er));free(path);return;}
    free(buf);free(path); spush(val_int(1)); push_ok();
}
static void prim_ls(Frame *e) {
    (void)e; int plen;char *path=pop_path("ls",&plen); if(!path) return;
    DIR *d=opendir(path); if(!d) { push_path_fail(path,plen,strerror(errno)); free(path); return; }
    struct dirent *ent; int base=sp,count=0;
    /* readdir returns NULL at the end and on an error; only an error sets errno */
    for(;;){errno=0; if(!(ent=readdir(d))) break; if(strcmp(ent->d_name,".")==0||strcmp(ent->d_name,"..")==0)continue;
        push_c_string(ent->d_name);count++;}
    int er=errno; closedir(d);
    if(er){ deep_free_values(&stack[base],sp-base); sp=base; push_path_fail(path,plen,strerror(er)); free(path); return; }
    spush(val_compound(VAL_LIST,count,sp-base+1));free(path); push_ok();
}

#ifndef SLAP_WASM
/* A peer that hangs up must make tcp-send return 'no, not raise SIGPIPE. macOS
   has no MSG_NOSIGNAL, and Linux has no SO_NOSIGPIPE. */
#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
/* recv on a connected socket gives up on a silent peer after 30 s; a listening socket must not (accept waits for clients). Returns -1 with errno set when an option fails. */
static int sock_setup(int fd) {
    struct timeval tv = {30, 0};
    /* tcp-send polls on its own, but OpenSSL's writes inside tcp-recv and tcp-close block. */
    if (setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv) < 0) return -1;
#ifdef SO_NOSIGPIPE
    int one = 1; if (setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one)) < 0) return -1;
#endif
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv) < 0) return -1;
    return 0;
}
/* A non-blocking connect that waits at most ms; errno is ETIMEDOUT on expiry. */
static int connect_bounded(int fd, const struct sockaddr *sa, socklen_t sl, int ms) {
    int fl = fcntl(fd, F_GETFL, 0); if (fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) < 0) return -1;
    if (connect(fd, sa, sl) < 0) {
        if (errno != EINPROGRESS) return -1;
        struct pollfd p = {fd, POLLOUT, 0}; int r = poll(&p, 1, ms);
        if (r < 0) return -1;
        if (r == 0) { errno = ETIMEDOUT; return -1; }
        int so = 0; socklen_t l = sizeof so;
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &so, &l) < 0) return -1;
        if (so) { errno = so; return -1; }
    }
    return fcntl(fd, F_SETFL, fl);
}
static int64_t pop_port(const char *who){int64_t p=pop_int();if(p<0||p>65535)die("%s: port %lld is outside 0-65535",who,(long long)p);return p;}
static long ms_left(struct timespec t0, long ms) { struct timespec t1; clock_gettime(CLOCK_MONOTONIC, &t1); return ms - ((t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000); }
/* A connected socket, or -1 with msg set. tcp-connect and tls-connect share it; who names the word. */
static int tcp_open(const char *who, const char *host, int hlen, int64_t port, struct timespec t0, char *msg, size_t cap) {
    if(memchr(host,0,hlen)){snprintf(msg,cap,"%s: the host contains a NUL byte",who);return -1;}
    struct addrinfo hints={0},*res; hints.ai_family=AF_UNSPEC; hints.ai_socktype=SOCK_STREAM;
    char ps[16]; snprintf(ps,sizeof(ps),"%lld",(long long)port);
    int err=getaddrinfo(host,ps,&hints,&res);
    if(err){snprintf(msg,cap,"%s: cannot resolve %s: %s",who,host,gai_strerror(err));return -1;}
    /* One 10 s deadline from t0 covers every address. getaddrinfo waits as long as the system resolver does. */
    int fd=-1,last=0;
    for(struct addrinfo *a=res;a&&fd<0;a=a->ai_next){
        long left=ms_left(t0,10000);
        if(left<=0){last=ETIMEDOUT;break;}
        fd=socket(a->ai_family,a->ai_socktype,a->ai_protocol);
        if(fd<0){last=errno;continue;}
        if(connect_bounded(fd,a->ai_addr,a->ai_addrlen,(int)left)<0||sock_setup(fd)<0){last=errno;close(fd);fd=-1;}
    }
    freeaddrinfo(res);
    if(fd<0){if(last==ETIMEDOUT)snprintf(msg,cap,"%s: %s:%s timed out after 10 s",who,host,ps);else snprintf(msg,cap,"%s: cannot connect to %s:%s: %s",who,host,ps,strerror(last));}
    return fd;
}
static void prim_tcp_connect(Frame *e) {
    (void)e; int64_t port=pop_port("tcp-connect"); int hlen;char *host=pop_string_path("tcp-connect",&hlen);
    char msg[512]; struct timespec t0; clock_gettime(CLOCK_MONOTONIC,&t0);
    int fd=tcp_open("tcp-connect",host,hlen,port,t0,msg,sizeof msg); free(host);
    if(fd<0){push_fail(msg);return;}
    if(shell_jmp) shell_sock(fd+1); spush(val_int(fd));push_ok();
}
/* The TLS session of each socket tls-connect made, by fd; NULL for a plain socket. */
static SSL **tls_of; static int tls_cap;
static SSL_CTX *tls_ctx;
static SSL *tls_get(int fd) { return fd < tls_cap ? tls_of[fd] : NULL; }
/* OpenSSL sends with write(2), which raises SIGPIPE when the peer has gone: MSG_NOSIGNAL cannot reach it,
   and Linux has no SO_NOSIGPIPE. SIGPIPE is ignored while a TLS call runs. */
static struct sigaction tls_sigpipe;
static void tls_enter(void) { struct sigaction ign = {0}; ign.sa_handler = SIG_IGN; sigaction(SIGPIPE, &ign, &tls_sigpipe); ERR_clear_error(); errno = 0; }
static void tls_leave(void) { sigaction(SIGPIPE, &tls_sigpipe, NULL); ERR_clear_error(); }
/* Why the TLS call that returned r failed, from OpenSSL's own strings. */
static const char *tls_why(SSL *s, int r) {
    static char why[256]; long v = SSL_get_verify_result(s); unsigned long e = ERR_get_error();
    if (v != X509_V_OK) snprintf(why, sizeof why, "certificate verify failed: %s", X509_verify_cert_error_string(v));
    else if (e) snprintf(why, sizeof why, "%s", ERR_reason_error_string(e) ? ERR_reason_error_string(e) : "an unnamed OpenSSL error");
    else if (SSL_get_error(s, r) == SSL_ERROR_SYSCALL) snprintf(why, sizeof why, "%s", errno ? strerror(errno) : "the peer closed the connection without close_notify, so the data may be cut");
    else if (SSL_get_error(s, r) == SSL_ERROR_ZERO_RETURN) snprintf(why, sizeof why, "the peer ended the TLS session");
    /* OpenSSL names a fatal error once; later calls on that session find an empty queue. */
    else if (SSL_get_error(s, r) == SSL_ERROR_SSL) snprintf(why, sizeof why, "the TLS session failed earlier; close the socket");
    else snprintf(why, sizeof why, "OpenSSL error %d", SSL_get_error(s, r));
    return why;
}
/* After a TLS call on a non-blocking socket returned r: wait for what OpenSSL asks, to read or to write,
   until ms after t0. 1 means call again; 0 means stop, with *why set when the time ran out or poll failed. */
static int tls_wait(SSL *s, int fd, int r, struct timespec t0, long ms, const char **why) {
    int se = SSL_get_error(s, r);
    if (se != SSL_ERROR_WANT_READ && se != SSL_ERROR_WANT_WRITE) return 0;
    long left = ms_left(t0, ms);
    struct pollfd p = {fd, se == SSL_ERROR_WANT_READ ? POLLIN : POLLOUT, 0};
    int pr = left > 0 ? poll(&p, 1, (int)left) : 0;
    if (pr == 0) *why = "the connect and the handshake took more than 10 s";
    else if (pr < 0) *why = strerror(errno);
    return pr > 0;
}
static void prim_tls_connect(Frame *e) {
    (void)e; int64_t port=pop_port("tls-connect"); int hlen; char *host=pop_string_path("tls-connect",&hlen);
    /* One 10 s deadline covers the connect and the handshake. */
    char msg[512]; struct timespec t0; clock_gettime(CLOCK_MONOTONIC,&t0);
    int fd=tcp_open("tls-connect",host,hlen,port,t0,msg,sizeof msg);
    if(fd<0){free(host);push_fail(msg);return;}
    /* The context becomes tls_ctx only once verification is on: in the shell a die returns, and a half-made
       context would verify nothing on the next line. */
    if(!tls_ctx){
        SSL_CTX *x=SSL_CTX_new(TLS_client_method());
        if(!x||!SSL_CTX_set_min_proto_version(x,TLS1_2_VERSION)||!SSL_CTX_set_default_verify_paths(x)){
            const char *rs=ERR_reason_error_string(ERR_get_error()); SSL_CTX_free(x); close(fd); free(host);
            die("tls-connect: OpenSSL cannot set up a TLS client: %s", rs ? rs : "no reason given"); }
        SSL_CTX_set_verify(x,SSL_VERIFY_PEER,NULL);
        SSL_CTX_set_mode(x,SSL_MODE_ENABLE_PARTIAL_WRITE|SSL_MODE_ACCEPT_MOVING_WRITE_BUFFER);
        tls_ctx=x;
    }
    SSL *s=SSL_new(tls_ctx); if(!s){ close(fd); free(host); die("tls-connect: out of memory for a TLS session"); }
    /* An IP address is checked against the certificate's IP names and sends no SNI (RFC 6066). */
    unsigned char ip[16]; int is_ip=inet_pton(AF_INET,host,ip)==1||inet_pton(AF_INET6,host,ip)==1;
    const char *why=NULL; int r=0; tls_enter(); int fl=fcntl(fd,F_GETFL,0);
    if(fl<0||fcntl(fd,F_SETFL,fl|O_NONBLOCK)<0) why=strerror(errno);
    else if(!SSL_set_fd(s,fd)) why="OpenSSL refused the socket";
    else if(is_ip?!X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(s),host):!SSL_set_tlsext_host_name(s,host)||!X509_VERIFY_PARAM_set1_host(SSL_get0_param(s),host,0))
        why="OpenSSL cannot check a certificate against this host name: it takes ASCII labels, no trailing dot, at most 255 bytes";
    else while((r=SSL_connect(s))!=1) if(!tls_wait(s,fd,r,t0,10000,&why)){ if(!why) why=tls_why(s,r); break; }
    if(!why&&fcntl(fd,F_SETFL,fl)<0) why=strerror(errno);
    if(why){ snprintf(msg,sizeof msg,"tls-connect: %s:%lld: %s",host,(long long)port,why);
        tls_leave(); SSL_free(s); close(fd); free(host); push_fail(msg); return; }
    tls_leave(); free(host);
    if(fd>=tls_cap){ int nc=fd+64; SSL **g=realloc(tls_of,(size_t)nc*sizeof *g); if(!g){ SSL_free(s); close(fd); die("tls-connect: out of memory for %d socket slots",nc); }
        memset(g+tls_cap,0,(size_t)(nc-tls_cap)*sizeof *g); tls_of=g; tls_cap=nc; }
    tls_of[fd]=s; if(shell_jmp) shell_sock(fd+1); spush(val_int(fd)); push_ok();
}
/* Ends a socket's TLS session, with close_notify when the peer still listens, then closes it. */
static int sock_close(int fd) {
    SSL *s = tls_get(fd);
    if (s) { tls_enter(); SSL_shutdown(s); tls_leave(); SSL_free(s); tls_of[fd] = NULL; }
    return close(fd);
}
static void prim_tcp_send(Frame *e) {
    (void)e; int len; unsigned char *buf = pop_byte_list_buf("tcp-send", &len);
    int fd = (int)pop_int(); spush(val_int(fd));
    /* One 30 s deadline bounds the whole call. A blocking send restarts its timeout each time the peer frees some room,
       so a peer that reads a trickle would hold it forever: the socket sends without blocking, and poll waits for room. */
    int fl = fcntl(fd, F_GETFL, 0); const char *err = NULL;
    if (fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) < 0) { free(buf); push_fail(strerror(errno)); return; }
    struct timespec t0; clock_gettime(CLOCK_MONOTONIC, &t0);
    SSL *s = tls_get(fd); if (s) tls_enter();
    for (size_t sent = 0; sent < (size_t)len && !err; ) {
        short want = POLLOUT;
        if (s) {
            int n = SSL_write(s, buf + sent, len - (int)sent);
            if (n > 0) { sent += n; continue; }
            int se = SSL_get_error(s, n);
            if (se == SSL_ERROR_WANT_READ) want = POLLIN; else if (se != SSL_ERROR_WANT_WRITE) { err = tls_why(s, n); break; }
        } else {
            ssize_t n = send(fd, buf + sent, len - sent, MSG_NOSIGNAL);
            if (n > 0) { sent += n; continue; }
            if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) { err = strerror(errno); break; }
        }
        long left = ms_left(t0, 30000);
        struct pollfd p = {fd, want, 0}; int r = left > 0 ? poll(&p, 1, (int)left) : 0;
        if (r < 0) err = strerror(errno); else if (r == 0) err = "timed out after 30 s";
    }
    if (s) tls_leave();
    if (fcntl(fd, F_SETFL, fl) < 0 && !err) err = strerror(errno);
    free(buf);
    if (err) { push_fail(err); return; }
    spush(val_int(1)); push_ok();
}
static void prim_tcp_recv(Frame *e) {
    (void)e; int64_t maxlen = pop_int(); if (maxlen < 1) die("tcp-recv: length must be at least 1, got %lld", (long long)maxlen);
    int fd = (int)pop_int(); spush(val_int(fd));
    static unsigned char buf[65536]; size_t want = maxlen < (int64_t)sizeof buf ? (size_t)maxlen : sizeof buf;
    SSL *s = tls_get(fd);
    if (s) {
        /* The socket's 30 s receive timeout ends a blocking read with EAGAIN, which OpenSSL reports as WANT_READ. */
        tls_enter(); int r = SSL_read(s, buf, (int)want), se = r > 0 ? SSL_ERROR_NONE : SSL_get_error(s, r);
        const char *why = se == SSL_ERROR_NONE || se == SSL_ERROR_ZERO_RETURN ? NULL : se == SSL_ERROR_WANT_READ ? "timed out after 30 s" : tls_why(s, r);
        tls_leave(); if (why) { push_fail(why); return; }
        push_byte_list(buf, r > 0 ? r : 0); push_ok(); return;
    }
    ssize_t n = recv(fd, buf, want, 0);
    if (n < 0) { push_fail(errno == EAGAIN || errno == EWOULDBLOCK ? "timed out after 30 s" : strerror(errno)); return; }
    push_byte_list(buf, n); push_ok();
}
static void prim_tcp_close(Frame *e) {
    (void)e; int fd=(int)pop_int();
    if(shell_jmp){
        int k=0; while(k<shell_socks_n && shell_socks[k]!=fd+1) k++;
        if(k==shell_socks_n){shell_sock(-(fd+1));return;}
        shell_socks[k]=shell_socks[--shell_socks_n];
    }
    if(sock_close(fd)) die("tcp-close: closing socket %d failed: %s", fd, strerror(errno));
}
static void prim_tcp_listen(Frame *e) {
    (void)e; int64_t port=pop_port("tcp-listen");
    int fd=socket(AF_INET,SOCK_STREAM,0); if(fd<0){push_fail(strerror(errno));return;}
    int opt=1;setsockopt(fd,SOL_SOCKET,SO_REUSEADDR,&opt,sizeof(opt));
    struct sockaddr_in addr={0};addr.sin_family=AF_INET;addr.sin_addr.s_addr=htonl(0x7f000001);addr.sin_port=htons((uint16_t)port);
    if(bind(fd,(struct sockaddr*)&addr,sizeof(addr))<0||listen(fd,128)<0){char msg[128];snprintf(msg,sizeof msg,"tcp-listen: port %lld: %s",(long long)port,strerror(errno));close(fd);push_fail(msg);return;}
    if(shell_jmp) shell_sock(fd+1); spush(val_int(fd));push_ok();
}
/* A client that resets before tcp-accept is done with it: accept fails with ECONNABORTED or EPROTO
   (Linux passes pending network errors through; see accept(2)) or EINVAL while the socket still
   listens, or accept succeeds and macOS then refuses socket options on it with EINVAL or ECONNRESET.
   That connection is gone, and the next accept waits for another, so tcp-accept takes the next one. */
static int accept_aborted(int sfd, int er, int accepted) {
    if (accepted) return er == EINVAL || er == ECONNRESET;
    if (er == ECONNABORTED || er == EPROTO) return 1;
    int on = 0; socklen_t l = sizeof on;
    return er == EINVAL && getsockopt(sfd, SOL_SOCKET, SO_ACCEPTCONN, &on, &l) == 0 && on;
}
/* More aborted clients in a row than a flood of hours makes: only a fault of the host reaches it. */
#define ACCEPT_ABORTS_MAX 1000000L
static void prim_tcp_accept(Frame *e) {
    (void)e; int sfd=(int)pop_int(); spush(val_int(sfd));
    for(long aborts=0;;){
        struct sockaddr_in ca; socklen_t al=sizeof(ca);
        int cfd=accept(sfd,(struct sockaddr*)&ca,&al), er=errno;
        if(cfd>=0){ if(sock_setup(cfd)==0){ if(shell_jmp) shell_sock(cfd+1); spush(val_int(cfd)); push_ok(); return; } er=errno; close(cfd); }
        if(!accept_aborted(sfd,er,cfd>=0)){ push_fail(strerror(er)); return; }
        if(++aborts==ACCEPT_ABORTS_MAX){ char msg[160]; snprintf(msg,sizeof msg,"%ld clients in a row reset before accept; the last: %s",aborts,strerror(er)); push_fail(msg); return; }
    }
}
#endif
static inline void prim_strfind_impl(Frame *e, int tagged) {
    (void)e; int nl,hl; unsigned char *needle=pop_byte_list_buf("str-find",&nl); unsigned char *hay=pop_byte_list_buf("str-find",&hl);
    int r=-1; for(int i=0;i<=hl-nl;i++) if(memcmp(hay+i,needle,nl)==0){r=i;break;}
    free(needle);free(hay);
    if(r<0) { if(tagged) push_none(); else die("str-find: not found"); }
    else { spush(val_int(r)); if(tagged) push_ok(); }
}
MUST_PAIR(strfind)
static void prim_str_split(Frame *e) {
    (void)e; int dl,sl; unsigned char *delim=pop_byte_list_buf("str-split",&dl); unsigned char *str=pop_byte_list_buf("str-split",&sl);
    if(dl==0) die("str-split: empty delimiter");
    int base=sp,count=0,pos=0;
    while(pos<=sl){int found=-1;for(int i=pos;i<=sl-dl;i++)if(memcmp(str+i,delim,dl)==0){found=i;break;}
        if(found<0){push_byte_list(str+pos,sl-pos);count++;break;}
        push_byte_list(str+pos,found-pos);count++;pos=found+dl;}
    spush(val_compound(VAL_LIST,count,sp-base+1));free(delim);free(str);
}
/* utf8-check: libc decodes, so slap holds no UTF-8 decoder. mbrtowc runs in a UTF-8 locale_t, so the
   global locale and LC_NUMERIC stay as they are. macOS's mbrtowc refuses overlong forms, truncated
   sequences and lone continuation bytes, but accepts surrogates and code points past U+10FFFF. A range
   check on the decoded value refuses those two. */
/* wasm may lack a UTF-8 locale, untested; then the primitive dies with its message. Alternative:
   a decoder in slap.c, which the house rules forbid. */
static void prim_utf8_check(Frame *e) {
    (void)e; static locale_t loc=(locale_t)0; int n; unsigned char *b=pop_byte_list_buf("utf8-check",&n);
    if(!loc){
        static const char *names[]={"en_US.UTF-8","C.UTF-8","UTF-8"};
        for(size_t i=0;i<sizeof names/sizeof *names&&!loc;i++) loc=newlocale(LC_CTYPE_MASK,names[i],(locale_t)0);
        if(!loc){ free(b); die("utf8-check: no UTF-8 locale; expected one of en_US.UTF-8, C.UTF-8 or UTF-8 from newlocale; run `locale -a` and install one"); }
    }
    locale_t old=uselocale(loc); mbstate_t st; memset(&st,0,sizeof st);
    int off=0, bad=-1;
    while(off<n){
        wchar_t wc; size_t r=mbrtowc(&wc,(const char*)b+off,(size_t)(n-off),&st);
        if(r==(size_t)-1||r==(size_t)-2||(wc>=0xD800&&wc<=0xDFFF)||(unsigned long)wc>0x10FFFF){ bad=off; break; }
        off+=r?(int)r:1; /* r is 0 for a NUL byte */
    }
    uselocale(old); free(b);
    if(bad<0){ spush(val_int(1)); push_ok(); } else { spush(val_int(bad)); push_no(); }
}
static void prim_args(Frame *e) {
    (void)e; int base=sp; for(int i=0;i<cli_argc;i++) push_c_string(cli_args[i]);
    spush(val_compound(VAL_LIST,cli_argc,sp-base+1));
}
static void prim_isheadless(Frame *e){(void)e;spush(val_int(headless_mode));}
static void prim_take_n(Frame *e){(void)e;prim_slice_n(1);}
static void prim_drop_n(Frame *e){(void)e;prim_slice_n(0);}
#define R(n,f) {#n,prim_##f,NULL}
#define M(n,f) {n,prim_##f,prim_##f##_must}
static void register_prims(void) {
    static struct{const char*n;PrimFn f,m;} t[]={
        R(dup,dup),R(drop,drop),R(swap,swap),R(over,over),R(dip,dip),R(apply,apply),
        R(plus,plus),R(sub,sub),R(mul,mul),R(div,div),R(mod,mod),
        {"fplus",prim_plus,NULL},{"fsub",prim_sub,NULL},{"fmul",prim_mul,NULL},{"fdiv",prim_div,NULL},
        R(band,band),R(bor,bor),R(bxor,bxor),R(shl,shl),R(shr,shr),
        R(eq,eq),R(lt,lt),{"flt",prim_lt,NULL},
        R(print,print),R(random,random),
        R(if,if),R(case,case),R(while,while),
        R(itof,itof),R(ftoi,ftoi),{"float-str",prim_float_str,NULL},{"float-bits",prim_float_bits,NULL},{"bits-float",prim_bits_float,NULL},R(fsqrt,fsqrt),
        R(ffloor,ffloor),R(fround,fround),R(fexp,fexp),R(flog,flog),R(fpow,fpow),R(fatan2,fatan2),
        R(len,size),R(push,push_op),M("pop",pop),
        M("get",get),M("long",long),M("peek",peek),M("put",put),R(cat,concat),
        R(reverse,reverse),R(zip,zip),{"take-n",prim_take_n,NULL},{"drop-n",prim_drop_n,NULL},R(range,range),
        R(fold,fold),R(each,each),R(filter,filter),R(sort,sort),M("index-of",indexof),
        R(at,at),R(into,into),R(edit,edit),
        R(millis,millis),R(datetime,datetime),R(calendar,calendar),R(box,box),R(free,free),R(lend,lend),R(mutate,mutate),
        R(dict,dict),R(insert,insert),R(of,of),R(remove,remove),
        {"dict-entries",prim_entries,NULL},
        R(tag,tag),R(must,must),R(pthen,pthen),
        R(read,read),R(write,write),R(ls,ls),{"render-midi",prim_render_midi,NULL},
        M("str-find",strfind),{"str-split",prim_str_split,NULL},{"utf8-check",prim_utf8_check,NULL},
        R(args,args),R(fail,fail),R(isheadless,isheadless),
#ifndef SLAP_WASM
        {"tcp-connect",prim_tcp_connect,NULL},{"tcp-send",prim_tcp_send,NULL},{"tcp-recv",prim_tcp_recv,NULL},
        {"tcp-close",prim_tcp_close,NULL},{"tcp-listen",prim_tcp_listen,NULL},{"tcp-accept",prim_tcp_accept,NULL},
        {"tls-connect",prim_tls_connect,NULL},
#endif
#ifdef SLAP_SDL
        R(clear,clear),R(pixel,pixel),{"fill-rect",prim_fill_rect,NULL},R(on,on),R(show,show),R(play,play),R(queued,queued),
#endif
        {NULL,NULL,NULL}};
    for(int i=0;t[i].n;i++){uint32_t s=sym_intern(t[i].n);prim_fns[s]=t[i].f;prim_must_fns[s]=t[i].m;}
}
#undef R
#undef M

/* A word the checker knows but this build lacks (SDL words in ./slap, tcp-* in wasm) stops the
   program before anything runs. */
static void refuse_missing_words(Token *toks, int n) {
    for(int i=0;i<n;i++){Token*t=&toks[i]; uint32_t w=t->as.sym;
        if(t->tag!=TOK_WORD||prim_fns[w]||!(ty_builtin[w]||w==S_ON||w==S_SHOW)) continue;
        current_loc=LOC_PACK(t->fid,t->line,t->col);
#ifdef SLAP_WASM
        die("'%s' is not in the wasm build: a browser has no TCP sockets. Remove the tcp-* and tls-connect words from this program.",sym_name(w));
#else
        die("'%s' needs the SDL build, but this is the terminal build. Build it with make slap-sdl and run ./slap-sdl.",sym_name(w));
#endif
    }
}
#ifndef SLAP_WASM
/* The stack on one line, bottom first, or (empty). */
static void shell_show_stack(void) {
    if (!sp) { puts("(empty)"); return; }
    int n = 0; for (int p = sp; p > 0; p -= val_slots(stack[p-1])) n++;
    int *ends = malloc((size_t)n * sizeof *ends); if (!ends) die("shell: out of memory listing %d values", n);
    for (int p = sp, k = n; p > 0; p -= val_slots(stack[p-1])) ends[--k] = p;
    for (int k = 0, start = 0; k < n; start = ends[k++]) { if (k) putchar(' '); val_print(&stack[start], ends[k] - start, stdout); }
    putchar('\n'); free(ends);
}
/* The shell: reads a line at a time from a terminal, checks it after the lines it accepted before,
   runs it, and prints the stack. A line that fails to check or to run is discarded: the stack, the
   global bindings, the `on` handlers and the sockets on the stack go back to what they were before it; files and
   network I/O it did stay done. Names are never bound twice, so a line only adds global bindings,
   and trimming the frame undoes it. A discarded line stays in the history as an empty line, so
   messages give line numbers as typed. Returns the last line's exit status. */
static int shell(Token *table, int table_count, Token *combined, int prelude_n) {
    char *line = NULL, *hist = strdup(""); size_t lcap = 0, hlen = 0; int hist_toks = 0, failed = 0;
    if (!hist) die("shell: out of memory");
    ty_shell = 1;
    /* A copy of the stack as the last kept line left it. */
    int sp0 = 0; Value *snap = NULL;
    for (;;) {
        fputs("> ", stdout); fflush(stdout);
        ssize_t n = getline(&line, &lcap, stdin);
        if (n < 0) { if (ferror(stdin)) die("shell: cannot read the terminal: %s", strerror(errno)); break; }
        const char *bad = memchr(line, 0, (size_t)n) ? "the line holds a NUL byte; a slap program is text"
            : hlen + (size_t)n + 1 > (size_t)16 << 20 ? "the session passed 16 MiB of input, the most a program holds; start a new one" : NULL;
        /* a line ended by ^D, not a newline, still ends here */
        int nl = n == 0 || line[n-1] != '\n';
        char *src = malloc(hlen + (size_t)n + 2); if (!src) die("shell: out of memory for %zu bytes of input", hlen + (size_t)n);
        memcpy(src, hist, hlen); memcpy(src + hlen, line, (size_t)n); if (nl) src[hlen + (size_t)n] = '\n'; src[hlen + (size_t)n + (size_t)nl] = 0;
        int binds0 = global_frame->bind_count;
        Value *volatile next = NULL;
        volatile int ok = 0, died = 0, toks = 0; jmp_buf jb; shell_socks_n = 0;
#ifdef SLAP_SDL
        int handlers0 = handler_count;
#endif
        if (bad) fprintf(stderr, "shell: %s\n", bad);
        else if (!setjmp(jb)) {
            shell_jmp = &jb;
            store_source_lines(src, FID_STDIN);
            tok_limit = TOK_MAX - prelude_n; lex(src, FID_STDIN); toks = tok_count;
            memcpy(&combined[prelude_n], tokens, (size_t)tok_count * sizeof(Token));
            int errors = infer_program(table, table_count, combined, prelude_n + toks, prelude_n);
            if (errors) fprintf(stderr, "%d type error(s)\n", errors);
            else {
                refuse_missing_words(&combined[prelude_n + hist_toks], toks - hist_toks);
                current_loc = LOC_PACK(FID_STDIN, 0, 0);
                eval(&combined[prelude_n + hist_toks], toks - hist_toks, global_frame, 1);
                /* A stack nested too deep to copy could not come back after a later line, so it fails this one. */
                next = malloc((size_t)(sp + 1) * sizeof(Value)); if (!next) die("shell: out of memory copying the stack");
                deep_copy_values(next, stack, sp);
                ok = 1;
            }
        } else died = 1;
        shell_jmp = NULL;
        if (ok) {
            for (int k = 0; k < shell_socks_n; k++) if (shell_socks[k] < 0 && sock_close(-shell_socks[k] - 1)) die("tcp-close: closing socket %d failed: %s", -shell_socks[k] - 1, strerror(errno));
            /* The last closure over a value nested too deep to free may be in the old copy. The line stands; the copy leaks. */
            current_loc = LOC_PACK(FID_STDIN, 0, 0);
            if (!setjmp(jb)) { shell_jmp = &jb; deep_free_values(snap, sp0); } else { died = 1; frames_waiting = NULL; frames_busy = 0; }
            shell_jmp = NULL; free(snap); snap = next; sp0 = sp; free(hist); hist = src; hlen = strlen(src); hist_toks = toks;
        } else {
            if (died) {
                /* What the line left on the stack and the aux stack is dropped unfreed: after an error it may be half moved. */
                for (int k = 0; k < shell_socks_n; k++) if (shell_socks[k] > 0) sock_close(shell_socks[k] - 1);
                asp = 0; staged_n = 0; eval_depth = 0; user_loc = 0; frames_waiting = NULL; frames_busy = 0;
                free(next); VCPY(stack, snap, sp0); sp = sp0; deep_copy_values(snap, stack, sp0);
                /* Like the stack, the line's bindings are dropped unfreed: freeing one nested too deep dies. */
                for (int k = binds0; k < global_frame->bind_count; k++) global_frame->bindings[k].tuples = global_frame->bindings[k].heap = 0;
                frame_trim(global_frame, binds0);
#ifdef SLAP_SDL
                while (handler_count > handlers0) free(event_handlers[--handler_count].handler_body);
#endif
            }
            free(src);
            char *h = realloc(hist, hlen + 2); if (!h) die("shell: out of memory");
            hist = h; hist[hlen++] = '\n'; hist[hlen] = 0; store_source_lines(hist, FID_STDIN);
        }
        failed = !ok || died;
        /* Showing a value nested past the C stack dies; the shell goes on. No one word is to blame. */
        current_loc = LOC_PACK(FID_STDIN, 0, 0);
        if (!setjmp(jb)) { shell_jmp = &jb; shell_show_stack(); } else { failed = 1; putchar('\n'); }
        shell_jmp = NULL; fflush(stdout);
    }
    putchar('\n');
    return failed;
}
#endif
int main(int argc, char **argv) {
    char stack_anchor; c_stack_base = &stack_anchor;
    body_starts_cap=1024; body_starts=calloc((size_t)body_starts_cap,sizeof *body_starts); if(!body_starts) die("out of memory for the body table");
#ifdef __EMSCRIPTEN__
    long stack_lim=4L<<20; /* -sSTACK_SIZE in the Makefile */
#else
    struct rlimit rl; if(getrlimit(RLIMIT_STACK,&rl)) die("getrlimit: cannot read the C stack limit: %s", strerror(errno));
    /* Past 8 MiB, RLIM_INFINITY included, the limit changes nothing: c_stack_max stops at 7 MiB. */
    long stack_lim=rl.rlim_cur>(rlim_t)(8L<<20)?8L<<20:(long)rl.rlim_cur;
#endif
    if(stack_lim<2L<<20) die("the C stack limit is %ld KB, and slap needs at least 2048 KB. Raise it with: ulimit -s 8192", stack_lim/1024);
    c_stack_max=stack_lim-(1L<<20)<7L<<20?stack_lim-(1L<<20):7L<<20;
    rng_state=(uint64_t)time(NULL)^((uint64_t)getpid()<<32); atexit(stdout_check);
#ifdef SIGXFSZ
    /* A file size limit (ulimit -f) then fails a write with EFBIG, which write reports, instead of
       killing the process in the middle of the write. */
    signal(SIGXFSZ, SIG_IGN);
#endif
    file_umask=umask(0); umask(file_umask);
    int check_only=0, profile=0;
    cli_args=xalloc((size_t)argc*sizeof(char*),"the argument list"); cli_argc=0;
    /* A flag stands before the program's own arguments, which may start with -- too. */
    int arg=1; for(;arg<argc&&argv[arg][0]=='-'&&argv[arg][1]=='-';arg++){
        if(strcmp(argv[arg],"--check")==0) check_only=1;
        else if(strcmp(argv[arg],"--headless")==0) headless_mode=1;
        else if(strcmp(argv[arg],"--profile")==0) profile=1;
        else {fprintf(stderr,"unknown flag: %s\nusage: slap [--check] [--headless] [--profile] [args...] < file.slap\n",argv[arg]);free(cli_args);return 1;}
    }
    while(arg<argc) cli_args[cli_argc++]=argv[arg++];
    prof_on=profile; syms_init(); register_prims();
    global_frame=frame_new(NULL);
    store_source_lines(PRELUDE, FID_PRELUDE);
    static Token combined[TOK_MAX], table[TOK_MAX]; int cpos=0;
    lex(PRELUDE, FID_PRELUDE); memcpy(combined,tokens,tok_count*sizeof(Token)); cpos=tok_count; eval(combined,cpos,global_frame,1);
    store_source_lines(TYPES, FID_BUILTIN); lex(TYPES, FID_BUILTIN);
    int table_count=tok_count; memcpy(table,tokens,table_count*sizeof(Token));
    current_loc=LOC_PACK(FID_STDIN,0,0);
#ifndef SLAP_WASM
    if(isatty(0)&&!check_only&&profile){fprintf(stderr,"slap: --profile expected a program on stdin, received a terminal. Run slap --profile < file.slap\n");return 1;}
    if(isatty(0)&&!check_only) return shell(table,table_count,combined,cpos);
#endif
#ifdef SLAP_WASM
    FILE *f=fopen("program.slap","r"); if(!f){fprintf(stderr,"error: cannot open 'program.slap'\n");return 1;}
#else
    FILE *f=stdin;
#endif
    /* stdin may never end (`./slap < /dev/zero`), so the program has a size bound: 16 MiB. */
    long sz=0,cap=4096; char *src=malloc(cap); long n;
    while(src&&(n=fread(src+sz,1,cap-sz,f))>0){ sz+=n;
        if(sz>16L<<20) die("the program is larger than 16 MiB; expected a slap source file. Check what stdin is redirected from.");
        if(sz==cap){cap*=2;src=realloc(src,cap);} }
    if(!src) die("out of memory reading the program: %ld bytes", cap);
    if(ferror(f)) die("cannot read the program from stdin: %s. Check what stdin is redirected from.", strerror(errno));
    src[sz]=0;
    { char *nul=memchr(src,0,sz); if(nul) die("the program holds a NUL byte at offset %ld; a slap program is text. Remove the byte, or write \\0 inside a string literal.", (long)(nul-src)); }
#ifdef SLAP_WASM
    fclose(f);
#endif
    if(sz==0){fprintf(stderr,"usage: slap [--check] [--headless] [--profile] [args...] < file.slap\n");return 1;}
    store_source_lines(src, FID_STDIN);
    int user_start=cpos;
    /* tokens hold no pointer into src: words are interned, strings and source lines are copies */
    tok_limit=TOK_MAX-cpos; lex(src, FID_STDIN); free(src); int user_tok_count=tok_count;
    current_loc=LOC_PACK(FID_STDIN,0,0);
    memcpy(&combined[cpos],tokens,user_tok_count*sizeof(Token)); cpos+=user_tok_count;
    int errors=infer_program(table,table_count,combined,cpos,user_start);
    if(errors>0){fprintf(stderr,"%d type error(s)\n",errors);return 1;}
    if(check_only){fprintf(stderr,"type check passed\n");return 0;}
    refuse_missing_words(&combined[user_start],user_tok_count);
    current_loc=LOC_PACK(FID_STDIN,0,0);
    /* Registered after stdout_check, so it runs first, on die too. */
    if(profile){ prof_last=prof_now(); atexit(prof_report); }
    eval(&combined[user_start],user_tok_count,global_frame,1);
    return 0;
}
