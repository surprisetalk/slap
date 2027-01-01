#!/usr/bin/env python3
"""Compares examples/lib/dusk.slap with Dusk's own machine in C, output for output.
Not part of make test, since it needs Dusk's source.

    python3 tests/dusk-refs.py path/to/duskos [programs] [seed]

It copies the source to a scratch directory and builds C's machine there twice: with Dusk in it, and bare, with the words of
the kernel alone. Then it runs on both: random instructions on the bare one, each followed by `dbg`, which prints the
registers, the flags and the stacks; the lines of Forth below; and all tests of Dusk. What a clock gives is taken out of both.
At last it boots Dusk with its screen on both, types and moves the mouse, and compares the pictures in Dusk's memory. C's
posix/sdl.c is built there with the SDL.h below, which opens no window, and slap with -DPOISON, which reads EVENTS."""

import os, random, re, shutil, subprocess, sys, tempfile, time

os.chdir(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
if len(sys.argv) < 2 or not os.path.isfile(sys.argv[1] + "/posix/vm.c"):
    sys.exit("dusk-refs: expected the path of Dusk's source folder, with a posix/vm.c in it, got " + repr(sys.argv[1:2]))
PROGRAMS = int(sys.argv[2]) if len(sys.argv) > 2 else 60
SEED = int(sys.argv[3]) if len(sys.argv) > 3 else 1

# The last one prints a checksum of all memory from the dead page to the end of the dictionary, so what the boot built is the same too
LINES = [
    '."hello"',
    "42 . nl> -7 . nl> $ff .x nl> 3 4 + 5 * . nl>",
    "100 7 /mod . spc> . nl> -100 7 / . nl> 1 31 lshift .x nl> $80000000 31 rshift . nl>",
    "-1 1 < . 1 -1 < . 5 5 = . 0 not . nl>",
    ": square dup * ; 12 square . nl> : fact dup 1 > if dup 1- fact * then ; 10 fact . nl>",
    ": count 0 begin dup . spc> 1+ dup 10 = until drop ; count nl>",
    'create data 1 , 2 , 3 , data 4 + @ . nl> "a text" stype nl>',
    "f<< tests/harness.fs 1 2 #eq",
    "f<< xcomp/deploy.fs stdout \"init.txt\" spitfile",
    "nosuchword",
    "$12345678 $9abcdef0 * .x nl> $ffffffff $ffffffff + .x nl> dbg",
    "needs lib/diag\n1 2 3 .S dbg",
    ": sum 0 $100 begin dup @ rot + 3 * swap 4 + dup here $fffffffc and = until drop ; sum .x nl>",
]
TESTS = "f<< tests/all.fs runall"

# o opens a line in Dusk's editor, and control and Return run it. Dusk then shows what it printed, where the mouse clicks and an
# arrow moves the caret
EVENTS = """text o
text 1 2 + . nl> 640 480 * . nl> 1000 7 / .
keydown 1073742048
keydown 13
keyup 13
keyup 1073742048
mousemove 28 18
mousedown 28 18
mouseup 28 18
keydown 1073741905
keyup 1073741905
mousemove 77 410""".split("\n")
# What posix/sdl.c needs of SDL. Each event comes once the picture has stood still for half a second. The last one is the end,
# which writes what the texture holds
SDL_H = r"""
#include <ctype.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#define SDLCALL
typedef pthread_mutex_t SDL_mutex; typedef pthread_t SDL_Thread; typedef int (*SDL_ThreadFunction)(void *);
typedef void SDL_Window, SDL_Renderer, SDL_Texture; typedef struct { int x, y, w, h; } SDL_Rect;
typedef struct { int type; struct { struct { int sym; } keysym; } key; struct { int x, y; } motion; struct { int button, state; } button; struct { char text[64]; } text; } SDL_Event;
enum { SDL_QUIT = 1, SDL_MOUSEMOTION, SDL_MOUSEBUTTONDOWN, SDL_MOUSEBUTTONUP, SDL_KEYDOWN, SDL_KEYUP, SDL_TEXTINPUT, SDL_BUTTON_LEFT = 1, SDL_BUTTON_MIDDLE, SDL_BUTTON_RIGHT, SDL_PRESSED = 1, KMOD_CTRL = 1 };
enum { SDLK_RETURN = 13, SDLK_BACKSPACE = 8, SDLK_TAB = 9, SDLK_ESCAPE = 27, SDLK_DELETE = 127, SDLK_INSERT = 1073741897, SDLK_HOME, SDLK_PAGEUP, SDLK_END = 1073741901, SDLK_PAGEDOWN, SDLK_RIGHT, SDLK_LEFT, SDLK_DOWN, SDLK_UP,
  SDLK_F1 = 1073741882, SDLK_F2, SDLK_F3, SDLK_F4, SDLK_F5, SDLK_F6, SDLK_F7, SDLK_F8, SDLK_F9, SDLK_F10, SDLK_F12 = 1073741893, SDLK_LCTRL = 1073742048, SDLK_LSHIFT, SDLK_LALT, SDLK_LGUI, SDLK_RCTRL, SDLK_RSHIFT, SDLK_RALT, SDLK_RGUI };
#define SDL_LockMutex pthread_mutex_lock
#define SDL_UnlockMutex pthread_mutex_unlock
#define SDL_GetThreadID(t) (*(t))
#define SDL_CreateWindow(...) ((void *)1)
#define SDL_CreateRenderer(...) ((void *)1)
#define SDL_CreateTexture(...) ((void *)1)
#define SDL_Init(x) 0
#define SDL_Delay(ms) usleep((ms) * 1000)
#define SDL_GetError() ""
#define SDL_GetModState() 0
#define SDL_EnableScreenSaver()
#define SDL_ShowCursor(x)
#define SDL_SetHint(...)
#define SDL_SetThreadPriority(x)
#define SDL_RenderClear(r)
#define SDL_RenderCopyEx(...)
#define SDL_RenderPresent(r)
#define SDL_GetClipboardText() strdup("")
#define SDL_SetClipboardText(s)
#define SDL_free free
static uint8_t shown[640 * 480 * 2], before[640 * 480 * 2], black[640 * 480 * 2];
static inline void SDL_Quit(void) { FILE *f = fopen("picture", "wb"); fwrite(shown, 1, sizeof shown, f); fclose(f); }
static inline SDL_mutex *SDL_CreateMutex(void) { static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER; return &m; }
static void *started(void *f) { ((SDL_ThreadFunction)f)(NULL); return NULL; }
static inline SDL_Thread *SDL_CreateThread(SDL_ThreadFunction f, const char *name, void *data) { static pthread_t t; pthread_create(&t, NULL, started, (void *)f); return &t; }
static inline void SDL_UpdateTexture(void *t, SDL_Rect *r, void *px, int pitch) { for (int y = 0; y < r->h && r->y + y < 480; y++) memcpy(shown + (r->y + y) * 1280 + r->x * 2, (char *)px + y * pitch, (r->x + r->w > 640 ? 640 - r->x : r->w) * 2); }
static inline int SDL_PollEvent(SDL_Event *e) {
  static FILE *f; static int still; char word[16], rest[64]; if (!f) f = fopen("events", "r");
  still = memcmp(before, shown, sizeof shown) || !memcmp(black, shown, sizeof shown) ? 0 : still + 1; memcpy(before, shown, sizeof shown);
  if (still < 50) return 0;
  still = 0; memset(e, 0, sizeof *e);
  if (fscanf(f, "%15s %63[^\n]", word, rest) != 2) { e->type = SDL_QUIT; return 1; }
  int down = strstr(word, "down") != NULL;
  if (!strcmp(word, "text")) { e->type = SDL_TEXTINPUT; strcpy(e->text.text, rest); }
  else if (!strncmp(word, "key", 3)) { e->type = down ? SDL_KEYDOWN : SDL_KEYUP; e->key.keysym.sym = atoi(rest); }
  else if (!strcmp(word, "mousemove")) { e->type = SDL_MOUSEMOTION; sscanf(rest, "%d %d", &e->motion.x, &e->motion.y); }
  else { e->type = down ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP; e->button.button = SDL_BUTTON_LEFT; e->button.state = down; }
  return 1; }
"""


def run(argv, stdin, seconds=300):
    start = time.monotonic()
    with open(stdin) as f:
        r = subprocess.run(argv, stdin=f, capture_output=True, timeout=seconds, cwd=None if argv[0] == "./slap" else os.path.dirname(argv[0]), env={**os.environ, "TZ": "UTC"})
    out = r.stdout.decode("latin-1").replace("Dumping memory to memdump.\n", "")
    # a date, and the number that a TCP connection starts from
    out = re.sub(r"\d{4}/\d\d/\d\d \d\d:\d\d:\d\d", "<date>", out)
    out = re.sub(r"(?m)^(\d+ Established \S+ \S+ \d+) -?\d+$", r"\1 <number>", out)
    return out, r.returncode != 0, r.stderr.decode("latin-1"), time.monotonic() - start


bad = 0


def compare(name, text, c, slap):
    """Runs the text on both. Gives the seconds that each took."""
    global bad
    want, want_failed, _, c_seconds = run([c, "-c", text], "/dev/null")
    got, failed, why, seconds = run(["./slap", *slap[1:], text], slap[0])
    if (got, failed) != (want, want_failed):
        bad += 1
        a, b = want.split("\n"), got.split("\n")
        at = next((i for i, (x, y) in enumerate(zip(a, b)) if x != y), min(len(a), len(b)))
        print(f"{name}: differs from line {at + 1} on\n  C    {a[at:at + 2]} failed: {want_failed}\n  slap {b[at:at + 2]} failed: {failed} {why.strip()[:300]}")
    return c_seconds, seconds


def value(rng):
    return rng.choice([0, 1, 2, 0x7FFFFFFF, 0x80000000, 0x80000001, 0xFFFFFFFF, 0xFFFFFFFE, rng.getrandbits(32), rng.getrandbits(8), rng.getrandbits(16)])


def load(reg, n):
    """ldr reg, [pc, 4], a branch over the next word, and that word. Here pc is one instruction ahead, where an ARM's is two."""
    return [0xE59F0004 | reg << 12, 0xEA000000, n]


FREE = [0, 1, 2, 3, 6, 11, 12]  # 4 holds a place in memory, 5 a shift, 8 to 10 belong to the kernel's words, and the rest to calls


def instruction(rng):
    cond = rng.choice([14] * 8 + [0, 1, 2, 3, 8, 9, 10, 11, 12, 13]) << 28
    rd, rn, rm = rng.choice(FREE), rng.choice(FREE + [15]), rng.choice(FREE + [15])
    kind = rng.randrange(10)
    if kind < 5:
        op = rng.choice([0, 1, 2, 3, 4, 5, 6, 7, 10, 12, 13, 14])
        flags = 1 if op == 10 else rng.randrange(2)
        if rng.randrange(2):
            second = 1 << 25 | rng.getrandbits(12)
        elif rng.randrange(3):
            second = rng.getrandbits(5) << 7 | rng.randrange(4) << 5 | rm
        else:
            second = 5 << 8 | rng.randrange(4) << 5 | 1 << 4 | rm
        return [cond | op << 21 | flags << 20 | rn << 16 | rd << 12 | second]
    if kind == 5:
        a, b = rng.sample(FREE, 2)
        return [cond | rng.choice([0, 8, 12]) << 20 | a << 16 | b << 12 | rng.choice(FREE) << 8 | 9 << 4 | rng.choice(FREE)]
    place = load(4, 0x10000 + rng.randrange(0, 64))
    up, first = rng.randrange(2) << 23, rng.randrange(2)
    moves = first and rng.randrange(2)
    shape = cond | up | first << 24 | moves << 21 | 4 << 16 | rd << 12
    if kind < 8:
        off = 1 << 25 | 5 if rng.randrange(3) == 0 else rng.choice([0, 1, 4, 255, 4095])
        return place + [shape | 1 << 26 | rng.randrange(2) << 22 | rng.randrange(2) << 20 | off]
    if kind == 8:
        place[2] &= ~1
        loads, sign = rng.choice([(0, 1), (1, 1), (1, 2), (1, 3)])
        off = rng.choice([0, 2, 30, 0xF0, 0xFE])
        return place + [shape | loads << 20 | 1 << 22 | (off & 0xF0) << 4 | 9 << 4 | sign << 5 | off & 15]
    # a word of the kernel that only counts: rS is no 0 and W is at most 31 where it is a shift
    word = rng.choice([24, 25, 26, 27, 28, 29, 30, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 44])
    return load(8, value(rng) or 3) + load(9, rng.randrange(32) if word in (38, 39) else value(rng)) + [0xF0000000 | word]


def program(rng):
    """A word of random instructions, and then code that the kernel writes, which it reads back. The word keeps the place where
    it returns to on the return stack."""
    out = [0xE52DE004, *[0xF0000019] * 6]  # six values on the stack
    for _ in range(60):
        out += load(rng.choice(FREE), value(rng)) + load(5, rng.randrange(32)) + instruction(rng) + [0xF000000B]
    return "create t " + " ".join(f"${n:x} ," for n in out + [0xE49DF004]) + " t execute" + f" ${rng.choice(FREE):x} ${value(rng):x} addlit, $9 ${value(rng):x} imm, SYSVARS $8 + @ $10 - dup @ swap $4 + dup @ swap $4 + dup @ swap $4 + @ dbg"


def pictures(dusk):
    """Dusk's picture after EVENTS, from C and from slap: 2 bytes for each pixel, the lowest row first."""
    with open(dusk + "/SDL.h", "w") as f:
        f.write(SDL_H)
    with open(dusk + "/events", "w") as f:
        f.write("\n".join(EVENTS))
    with open(dusk + "/posix/sdl.c") as f:
        text = f.read()
    size = "\twidth = 800;\n\theight = 600;\n"
    closed, load = "'no (drop (SIZE RPC cell!) dip false)", '"./lib/'
    with open("examples/dusk-sdl.slap") as f:
        source = f.read()
    if text.count(size) != 1 or source.count(closed) != 1 or source.count(load) != 1:
        sys.exit("dusk-refs: expected one size of the screen in posix/sdl.c, and one closed window and one import in dusk-sdl.slap")
    with open(dusk + "/posix/sdl.c", "w") as f:
        f.write(text.replace(size, "\twidth = 640;\n\theight = 480;\n"))
    subprocess.run(["make", "posix/boot-sdl.h"], cwd=dusk, check=True, capture_output=True, timeout=120)
    subprocess.run(["cc", "-w", "-I.", "-o", "dusk-sdl", *(f"posix/{n}.c" for n in ("dusk-sdl", "sdl", "vm", "opts", "tardrv", "io", "time")), "-lpthread"], cwd=dusk, check=True, timeout=120)
    subprocess.run(["./dusk-sdl"], cwd=dusk, check=True, capture_output=True, timeout=120)
    build = subprocess.run(["make", "-n", "-B", "slap"], check=True, capture_output=True, text=True).stdout
    subprocess.run(build.replace("-o slap ", f"-DPOISON -w -o {dusk}/slap "), shell=True, check=True, timeout=300)
    # when the window closes, it writes the picture
    source = source.replace(closed, """'no (drop 'screen of 2 shr =from swap from from SCR-W SCR-H mul 2 div add copy-out =words SIZE RPC cell! swap
      args 1 get (fail) else pile (words (=w 4 (=i w i 8 mul shr 255 band itob push) for) each) build write (fail) else drop false)""")
    source = source.replace(load, f'"{os.path.relpath("examples/lib", os.getcwd())}/'.replace('"', '"./'))
    # the boot is over long before the 40th tick
    events = "".join(f"{40 + 10 * i} {e}\n" for i, e in enumerate(EVENTS))
    subprocess.run([dusk + "/slap", "--headless", dusk, dusk + "/slap-picture"], input=source, text=True, check=True, stdout=subprocess.DEVNULL, timeout=120, env={**os.environ, "SHOTS": str(60 + 10 * len(EVENTS)), "EVENTS": events})
    return [open(f"{dusk}/{name}", "rb").read() for name in ("picture", "slap-picture")]


with tempfile.TemporaryDirectory() as scratch:
    dusk, bare = scratch + "/dusk", scratch + "/bare"
    shutil.copytree(sys.argv[1], dusk, ignore=shutil.ignore_patterns(".git"))
    shutil.copytree(dusk + "/posix", bare + "/posix")
    for name in ("bootstring", "fstar"):
        with open(f"{bare}/posix/{'boot' if name == 'bootstring' else name}.h", "w") as f:
            f.write(f'unsigned char {name}[] = "";')
    subprocess.run(["make", "-B", "dusk"], cwd=dusk, check=True, capture_output=True, timeout=120)
    subprocess.run(["cc", "-w", "-o", "dusk", *(f"posix/{n}.c" for n in ("dusk-stream", "vm", "opts", "tardrv", "io", "time"))], cwd=bare, check=True, timeout=120)
    with open(bare + "/run.slap", "w") as f:
        f.write(f'"{os.path.relpath("examples/lib/dusk.slap", os.path.realpath(bare))}" import\n\'terminal platform args 0 get (fail) else " bye" cat "" dusk-run\n')
    for i in range(PROGRAMS):
        compare(f"random program {i} of seed {SEED}", program(random.Random(f"{SEED} {i}")), bare + "/dusk", [bare + "/run.slap"])
    for i, line in enumerate(LINES):
        took = compare(line, line, dusk + "/dusk", ["examples/dusk-run.slap", dusk])
        if not i:
            print(f"a boot takes {took[0]:.2f} s in C and {took[1]:.2f} s in slap")
    took = compare("Dusk's tests", TESTS, dusk + "/dusk", ["examples/dusk-run.slap", dusk])
    want, got = pictures(dusk)
    differ = sum(want[i:i + 2] != got[i:i + 2] for i in range(0, 640 * 480 * 2, 2))
    if len(got) != len(want) or differ or not any(want):
        bad += 1
        print(f"Dusk's screen: {differ} of {640 * 480} pixels differ, in {len(got)} bytes where C has {len(want)}, {sum(map(bool, want))} of them not 0")
    print(f"Dusk's tests take {took[0]:.1f} s in C and {took[1]:.1f} s in slap")
print(f"dusk-refs: {PROGRAMS} random programs, {len(LINES)} lines, Dusk's tests and its screen, {bad} differ")
sys.exit(bool(bad))
