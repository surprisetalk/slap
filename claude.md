# claude.md

Guidance for working in this repo. The language is documented in readme.md, and each part of `slap.c` in a comment above it.

## Build and run

```bash
make slap                        # the terminal build (gnu99, -O3, OpenSSL)
make slap-sdl                    # with SDL2
make slap-asan                   # the test build: ASan, UBSan and POISON, and a warning is an error
make slap-wasm FILE=prog.slap
./slap [--check] [--headless] [--profile] [--show] [args...] < file.slap
```

- `./slap` refuses `'window platform` before anything runs. `--check` and `--headless` take it.
- `"./lib/json.slap" import` is relative to the file that says it, and to the working directory in a pipe. A file sees only what it imports itself.

## Tests

```bash
make test                               # tests/suite.py: every check, in parallel. It fails past 10 s
make test-slow                          # the TCP timeouts
.githooks/pre-push                      # suite.py push: CPU budgets and real-time audio fail it. Network checks go to .status.json
make status                             # reads .status.json only. Red when it graded a commit other than origin/main
python3 tests/run_slap.py 1000 1500     # random programs with those seeds, after its fixed cases
```

- `tests/run_slap.py` runs each case on `slap` and on `slap-asan`. After a change to the checker or the code writer, also run it over hundreds of new seeds, and `tests/run_code.py` over thousands.
- A new error gets a case in `C`, the list of refusals there: a program and what its message holds. A wrong answer that was fixed goes in `RUNS`, with what the program prints. New behaviour of a word gets an assertion in `tests/expect.slap`.
- A bug gets a failing test first. Check that it fails on the old binary: a test that cannot fail is not a regression test.
- A readme sample in a `slap` block runs in the suite. What follows each `-->` is a line of its output. From a line `-- line N` on, the block is the exact error. A sample that names a window's or a socket's word is only checked.
- Each word needs its name in backticks in readme.md. A row of its tables that gives a type is compiled.
- A check that reads only committed files goes in `steps()` of suite.py, so the pre-commit hook runs it. One that times the CPU or the clock goes in `push()`. One that needs the network goes in `push()` and `LIVE`.
- The suite keeps every core busy to its end, so its floor is the CPU time of all steps. In Low Power Mode (`pmset -g` shows `powermode 1`) that is close to 10 s. When the limit fails there, time the parent commit before you look for a slow step.
- `PCM` in `tests/harness.py` holds the length and the SHA-256 of what each decoder gives for a test file. They were recorded while C decoders still checked them. A change that alters a library's output on purpose records the new hash, and its commit says why.
- `tests/run_slap.py` compares a hash of what each window shows, tick by tick. `SHOTS` and `EVENTS` drive a headless run of `slap-asan`, and of no other build: a number of ticks, and lines like `3 text abc`.
- Never link SDL into an ASan build. On macOS, sdl2-compat cannot load SDL3 under ASan, and each run opens two dialogs on the user's screen. Use `slap-asan --headless`.
- macOS ignores `ulimit -v`, so a program that allocates without end fills the disk with swap and takes the machine down. Never run one: no `read` of `/dev/zero`, `/dev/urandom` or a FIFO. A test of a limit reads a bounded input, such as a file one byte past it. Run unbounded experiments on pc (Linux) under `ulimit -v`.
- A program can loop for ever. Run an experiment under a timeout, such as `perl -e 'alarm 5; exec @ARGV' ./slap`.

### Against other implementations

- `tests/pico8/*.p8` carts are compared pixel for pixel with `.ref` renders from zepto8. After changing a cart, remake the refs with `tests/pico8/refs.sh`, which runs zepto8 on pc. After changing lua.slap's numbers or drawing, run `python3 tests/pico8/fuzz.py 40 <seed>`: random carts against zepto8.
- `tests/tic80/*.lua` carts (`-- script: lua` and `-- frames: N`) are compared with renders from TIC-80's core v1.1.2837, built on pc by `tests/tic80/build.sh`. Remake the refs with `tests/tic80/refs.sh`. After changing a tic80 word, run `python3 tests/tic80/fuzz.py 200 <seed>`. TIC-80 steps a line in C `float`, so lua.slap rounds to float32 there.
- `python3 tests/dusk-refs.py path/to/duskos [programs] [seed]` builds Dusk's machine in C and compares `examples/lib/dusk.slap` with it. Run it after changing dusk.slap or dusk-sdl.slap, with a seed that no run has used.
- `python3 tests/decker-refs.py path/to/decker [programs] [seed]` builds Decker's lilt and compares `examples/lib/lil.slap` and `examples/lib/deck.slap` with it, on Decker's tests and decks and random ones. It then uses Decker's decks, and random ones of odd widgets, in `examples/lib/decker.slap`, through `tests/decker-play.slap`, and in Decker. The random ones are also packed every few lines. Run it after changing one of them, with a seed that no run has used.
- `make test-uxn-refs` compares `examples/lib/uxn.slap` with raven's renders (network on the first run, then `tests/.uxn-refs/`). Run it after touching the Screen path. The count of 60 frames matches raven's harness and is load-bearing. `tests/uxn-refs.slap` also checks that still ROMs stay still and moving ones move. For a clean speed, run `make uxn-ref-screen-256-176-0-moves` alone.

## Architecture

`parse` → `walk` twice → `write_fn` → `vm`.

- **Types** are terms in one array, `ty`. `find` follows bindings and `unify` binds. A `T_SEQ` is a container, and its `b`, a `T_KIND`, says the kinds it may be.
- **The first walk** infers each word's general type and resolves each name. **The second** (`elab`) writes a word out at each call and `emit`s `IR`, and a word with an effect becomes one `Fn` for each set of types.
- **Regions** (`rg`), in the second walk, say which pile a ref belongs to, and whether it was viewed, changed or finished. Two become one only in `meet`.
- **`settle_ir` and `carry`** then find each call's instance and what it does to the piles it takes, and `facts` what may be released. `ir` turns each `IR` into code. A value waits in `lz` until an op reads it, so an op that writes on a place calls `writes_on` first.
- **The prelude** is `PRELUDE`, slap text. A word that can be written in slap goes there.

A word that reaches outside of a program belongs to a platform: its name goes in `platforms`. A new primitive needs a row in `WORDS` with its type, its code in `sys` or in `ir` and `vm`, a row in readme.md and a case in the tests.

## Invariants

- The run time trusts the checker. It never checks what the checker proves: types, stack depth, a record's keys, a case's tags, who owns a pile, and what a ref points into. A hole in the checker shows as damaged memory or a wrong answer, and `POISON` exists to make it stop there instead.
- What a pile holds never moves, and a list never changes. Every ref, slice and shared list depends on both.
- A pile, a stack and a socket have one owner. A name, a copy, a drop and a container refuse them.
- A body releases what it made at its end, unless something that outlives it can lead there. When you add a way to keep a value (a new container, a new kind of store), say so in `holds` and `facts`, or the release comes too early.
- A loop's body is planned from its second walk, so it is checked against the piles and names of an earlier turn.
- Whatever the program's data can size goes on a slap stack, never in a C buffer. What recurses on the C stack (`parse`, `unify`, `prt`, `eqv`) ends in the message of `on_fault`.
- Every limit has a message that names it: words, types, steps, brackets, stacks, and a stack's bytes. Removing one exposes what it was hiding, so check each user of the value first.
- Ints wrap at 64 bits. Division by zero and a shift outside 0 to 63 stop the program.
- Every failure at run time exits nonzero and says what was expected and what arrived. Never clamp, default or skip to keep running.
- A library gives `'no` with a reason for input that it cannot read. `(fail) else` stays only after a check of the same condition, or on what the program built itself.

## Writing slap

- A file asks for the platforms that it uses, and no more: `'terminal platform  'files platform` before its imports. `harness.given` adds them to a test's snippet.
- A top-level word starts with its name: `'name [takes] [gives]`, and under it, 2 columns in, `(body) effect def`, or `(body) =name` after an effect of its own. A constant stays `640 =W`.
- Finish a list and give it a name, then read it by name: that copies two words. State that changes stays on the stack in one record, and `edit` works on a field in place.
- A value above the state hides it. Name what you read before you read more.
- A loop whose state holds a list, a ref or a body keeps what every turn makes. `--show` names such loops. Keep numbers in the state instead, such as a place in a pile.
- A word that calls itself sees only the names bound before its effect.
- A program that runs for months keeps what changes in a `stack`, since a pile never shrinks.
- A line of a program or a library has 120 columns at most, but for a text that is longer, and a check and its body stay on one line. `slap.c` keeps its long lines.
- A text of many parts is a row: `["track " k int-str ": " why] "" join`. A chain of `cat` is for two or three parts, or for a loop that runs often.
- A format is read with `reader.slap`: each check is a line that ends in `rd-refuse`, and nothing nests inside it. After a failure a number is 0 or -1, so test one before you divide by it.
- A record that is only read has a decoder: `{} d-succeed`, then `"x" jd-int jd-field ('x with) d-and` for each field. One that is read and written has a codec of codec.slap.
- A byte or a key has a name: `QUOTE` and the like in reader.slap, `KEY-LEFT` and the like in keys.slap. 
