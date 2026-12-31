![FontBook](assets/fonts.png)

<p align="center">
  <img src="assets/life.gif" width="240" alt="Game of Life">
  <img src="assets/flock.gif" width="240" alt="Boids flocking">
  <img src="assets/ant.gif" width="240" alt="Langton's ant">
</p>

# slap

A stack-based programming language with static type inference and linear types. Single-file C99 interpreter.

## install

```bash
brew install surprisetalk/tap/slap
```

Or build from source:

```bash
make slap
```

## quick start

```bash
echo '2 3 plus print' | slap        # → 5
slap < examples/euler/1.slap        # → 233168
```

With a terminal on stdin, `slap` is a shell. It prints the stack after each line, and a line that fails to check or to run is discarded: the stack, the names it bound, the handlers it registered with `on` and the sockets on the stack go back to what they were before it. Files it wrote and network I/O it did stay done. A box or socket may wait on the stack between lines, each line must close its own brackets, and the session's lines together hold at most a program's tokens. At the end of input the shell exits with the last line's status.

```
$ slap
> 1 2 plus
3
> dup 'x let
3
> x 0 div

-- ERROR <stdin>:3:5 ---------------------------------

    div: division by zero
...
3
```

For the SDL graphics build:
```bash
make slap-sdl                        # requires SDL2
slap-sdl < examples/life.slap
```

CLI:
```
slap [--check] [--headless] [--profile] [args...] < file.slap
  --check      type-check only, no execution
  --headless   (SDL) run without a window: show runs the tick handlers and the render body each frame until a handler fails
  --profile    at exit, print to stderr one `word;word;word nanoseconds` line per call path, then the words that copied the most bytes
```

A run (not `--check`) dies before anything executes if the program names a word this build lacks: the SDL words in the terminal build, `tcp-*` in the wasm build. The scan reads every token, so a word in a branch that never runs is refused too.

`--profile` output is folded stacks. Recursion folds into one frame, and primitives are frames, and so is a name that copies a list, so time spent in a body that `each` or `if` runs goes to the words in that body. Draw it with [FlameGraph](https://github.com/brendangregg/FlameGraph):

```bash
./slap --profile args < prog.slap 2> prog.folded
flamegraph.pl --countname=ns prog.folded > prog.svg
```

Below the stacks come the 20 words that copied the most bytes of lists, dicts and boxes, each with the word around it. A big list read by name in a loop shows up first (`flamegraph.pl` skips these lines and says how many):

```
copied 310600000 bytes, 121347 times: xs in fill-row
```

System primitives:
- `args` — pushes list of CLI positional args (strings)
- `isheadless` — pushes 1 if `--headless`, else 0
- `render-midi` (`midi parts -- {'rate 'pcm} ok | msg no`) — play a decoded MIDI file through SoundFonts into the same audio record, at 44.1 kHz. `midi` is `{'division 'events}` as `midi-decode` in `examples/lib/midi.slap` gives it: ticks per quarter note, and 10-byte events (tick, status, channel, a, b). `parts` is a list of `{'channel 'font}` records, a font path for each channel that plays; channels may share a font, and each font loads once. Events sort by tick; at one tick, control, program, pitch bend and tempo events come first, then notes, each in the order given, so a program change in another track still sets up a note at its tick, and a note that ends at the tick it starts still ends. The tempo events time them (120 bpm before the first). The MIDI's own bank select and program changes pick the presets, and a channel starts on preset 0 (channel 9 on drum kit 0, bank 128). A preset the font lacks is refused, never replaced: `channel 0 asks for preset 19 in bank 0 at 0:00, which Jeux14.sf2 lacks`. A font that does not follow General MIDI numbers its own presets, so a GM program can name the wrong one without a refusal: in Jeux 1.4, GM's church organ (19) is Gamba 8. Other refusals: a note on a channel no part names, a font that is missing or not a SoundFont, a channel named twice or outside 0-15, a file with no notes, and audio past 1 GiB (about 101 minutes). An event list that is not well formed is a bug in the code that built it, so it stops the program. The audio runs to the last event, then until every voice falls silent; a note still sounding 10 s after the last event is refused (`notes still sound 10 s after the last event at 3:12: a note on lacks its note off, or the sustain pedal stays down`), and so is a key the preset holds no sample for, since it would play silence. Past 256 notes at once, the oldest voice stops. The whole render is scaled so its loudest sample sits 1 dB below full scale, so a loud chord never clips and a quiet work plays as loud as a loud one; a render that is silent throughout is refused. There is no reverb. [TinySoundFont](vendor/readme.md) renders it

## language tour

### arithmetic and stack

Values go on a stack. Words consume and produce values.

```slap
2 3 plus             -- 5
10 3 sub             -- 7
4 5 mul              -- 20
15 4 div             -- 3
15 4 mod             -- 3
```

A number is digits, with an optional leading `-` and `.digits`. It ends at a space or a bracket, so `5incr` and `0x10` are errors.

Stack manipulation:

```slap
3 dup                -- 3 3
4 1 drop             -- 4     (drop 1 item)
6 5 swap             -- 5 6
7 8 (1 plus) dip     -- 8 8   (apply under top)
(2 3 plus) apply     -- 5     (run a body)
```

### floats

`plus`, `sub`, `mul`, `div`, `lt` and `sort` take ints. `fplus`, `fsub`, `fmul`, `fdiv` and `flt` take floats, and `fdiv` follows IEEE (`1.0 0.0 fdiv` is `inf`). `eq` takes any copyable type. `itof` and `ftoi` convert. `float-str` gives the shortest of `%.15g`, `%.16g` and `%.17g` that reads back as the same float, with a point or an exponent, or `nan`, `inf` or `-inf`. `float-bits` and `bits-float` convert between a float and its IEEE 754 binary64 bits as an int.

```slap
2.0 3.0 fplus        -- 5.0
9.0 fsqrt            -- 3.0
42 itof              -- 42.0
3.7 ftoi             -- 3
0.1 0.2 fplus float-str  -- "0.30000000000000004"
1.0 float-bits       -- 4607182418800017408
4607182418800017408 bits-float  -- 1.0
2.0 3.0 fpow         -- 8.0
1.0 flog             -- 0.0
```

### symbols

Atomic identifiers. Prefixed with `'`.

```slap
'hello               -- 'hello
'hello 'hello eq     -- 1
'hello 'world eq     -- 0
```

### booleans

A test leaves an int: `0` is false, any other is true. There are no words for the two.

```slap
1 1 and              -- 1
0 1 or               -- 1
1 not                -- 0
3 5 lt               -- 1
5 3 gt               -- 1
3 3 eq               -- 1
```

### definitions

`let` takes value-then-name. A body written right before `'name let` defines a word: looking the name up runs it. Any other value bound by name is pushed when looked up; `apply` runs a body value.

```slap
-- a body written before its name: a word
(2 mul) 'double let
5 double              -- 10

-- any other value: pushed on lookup
42 'answer let
answer                -- 42
[(2 mul)] first 'twice let
5 twice apply         -- 10
```

A word whose body is a body pushes that body when it runs:

```slap
((1 2 3)) 'foo let
foo                   -- (1 2 3) on stack
```

### control flow

```slap
-- if: condition then two branches
10 dup 5 lt (2 mul) (3 mul) if    -- 30

-- case: one clause per tag (see tagged unions)
5 'big tag {'big (2 mul) 'small (3 mul)} case  -- 10

-- while: loop
1 (dup 100 lt) (2 mul) while  -- 128
```

### recursion

A name is self-visible inside its own body, so recursion needs no keyword:

```slap
(dup 1 le (drop 1) (dup 1 sub factorial mul) if) 'factorial let
5 factorial            -- 120

(dup 1 le () (dup 1 sub fib swap 2 sub fib plus) if) 'fib let
10 fib                 -- 55

(dup 0 eq (drop) (swap over mod gcd) if) 'gcd let
12 8 gcd               -- 4
```

### closures

Functions capture their defining scope:

```slap
('n let (n plus)) 'make-adder let

5 make-adder 'add5 let  -- a body made at runtime: a value
3 add5 apply print     -- 8
7 add5 apply print     -- 12

('lo let 'hi let (dup lo le not swap hi lt and)) 'make-between let
10 1 make-between 'in-range let
5 in-range apply print   -- 1
15 in-range apply print  -- 0
```

A word that has made a body cannot then bind a value holding one with `let`: a body keeps the names of the word that made it alive, so the binding could keep itself alive and never be freed. Bind such a value before the word makes its first body, or in a word of its own.

A body passed as an input is a value: `apply` runs it, and the name passes it on as it is:

```slap
('pred let dup 0 gt (dup pred apply drop 1 sub pred countdown) () if) 'countdown let
5 (2 mod 0 eq) countdown  -- applies pred at each step, terminates at 0
```

## data types

### lists

```slap
-- creation
[]                          -- []
[1 2 3]                     -- [1 2 3]
0 5 range                   -- [0 1 2 3 4]

-- mutation (pop/get/put return tagged; must unwraps or panics on no)
[] 10 push 20 push            -- [10 20]
[10 20 30] pop must             -- [10 20] 30
[10 20 30] 1 get must           -- [10 20 30] 20  (a read leaves the list)
[10 20 30] len                  -- [10 20 30] 3
[10 20 30] 1 get must nip       -- 20            (nip drops the list)
[10 20 30] 99 1 put must        -- [10 99 30]

args 1 get nip "out.txt" default -- the second argument, or a default

-- joining
[1 2] [3 4] cat                 -- [1 2 3 4]

-- slicing (clamped; no tagged result)
[1 2 3 4 5] 3 take-n            -- [1 2 3]
[1 2 3 4 5] 2 drop-n            -- [3 4 5]

-- higher-order
[1 2 3] (2 mul) each            -- [2 4 6] (map is spelled `each`)
[1 2 3 4 5] (2 mod 1 eq) filter -- [1 3 5]
[1 2 3] 0 (plus) fold           -- 6

-- sorting and searching
[3 1 2] sort                    -- [1 2 3]   (ints only)
[1 2 3] reverse                 -- [3 2 1]
[1 2 2 3 3] dedup               -- [1 2 3]
[10 20 30] 20 index-of must     -- 1

-- structural
[1 2 3] [4 5 6] zip         -- [{'a 1 'b 4} {'a 2 'b 5} {'a 3 'b 6}]
[[1 2] [3 4]] flatten        -- [1 2 3 4]
```

`len` and `get` leave the list on the stack, under what they read, so a program that reads a list again needs no `dup`. A read or write at an index gives a result, since a list's type says nothing of its length. When a miss is a case the program handles, use `default`, `then` or `case`. Use `must` when a miss is a bug in the program: it stops there and names the index and the length. For values of a fixed shape, use a record, whose keys the checker proves.

### bodies

Parenthesized code. `apply` runs one.

```slap
(10 20 30) apply             -- pushes 10 20 30
```

### records

Key-value maps keyed by symbols.

```slap
{'x 10 'y 20}                -- record
{'x 10 'y 20} 'x at          -- 10
{'x 10 'y 20} (1 plus) 'x edit  -- {'x 11 'y 20}
{'x 10 'y 20} 30 'x into     -- {'x 30 'y 20}
5 'n let {'x n 'y n 1 plus}  -- {'x 5 'y 6}
```

`at` and `edit` never fail: the checker proves the record has the key, and refuses the program otherwise. A record's type names its keys and the type of each value, `dict "x" int insert "y" int insert rec`. A record has the keys its literal names: the literal runs its code where the program reaches it, so a value can come from a name or a computation. `into` replaces the value of a key the record has, and the new value may have another type; it never adds a key, so `{} 10 'x into` is refused. A word that reads `'k` from its input takes any record that has `'k`, so every caller must pass one. Records in one list, or left by the two branches of an `if`, have the same keys. The key is written as a literal right before `at`, `into` or `edit`; for keys that are data, use a dict.

A write to a list in a record, as in `(1 i put must) 'cells edit`, costs one element at any size: a list has one owner, so a write is always in place.

### dicts

Maps from strings to values of one type.

```slap
dict "a" 1 insert "b" 2 insert  -- a dict of ints
"a" of must                     -- 1, with the dict still under it
drop "b" remove dict-keys       -- the dict and ["a"]
drop dict-entries               -- the dict and [{'key "a" 'value 1}]
```

`of` gives `value ok`, or `key no` for a key the dict does not have. `each` and `fold` take only lists. Iterate a dict with `dict-entries`: it leaves the dict and a list of its entries as records `{'key str 'value v}`, in no set order. `dict-entries nip 0 ('value at plus) fold` sums the values. To map the values, fold the entries into a new dict: `dict-entries nip dict (dup 'key at swap 'value at 10 mul insert) fold`. A bound dict is copied by each lookup, so two names never share one.

### strings

Strings are lists of bytes. A literal holds its UTF-8 bytes, which is what `read` and `tcp-recv` return, so a literal equals the same text read from a file. Escapes: `\n \t \\ \" \0`. `read`, `write` and `ls` fail with the path and the C library's reason: `"todo.json: No such file or directory" no`. strings.slap's `is-missing` (`msg path -- int`) tells a missing file from any other failure. `write` replaces a regular file whole: it writes a hidden temp file in the file's directory and renames that over the old one, so a crash, a full disk or a size limit leaves the old file. It follows a symlink and keeps the file's mode and group. Where a replacement could not match the old file (another owner, a second hard link, a directory you may not write) and for a device such as `/dev/null`, it writes in place, where a failure leaves a short file. ACLs and extended attributes are not kept.

```slap
"hello" len nip              -- 5
"hello" 0 get must nip       -- 104
"é" len nip                  -- 2 (two UTF-8 bytes)
"ab" "cd" cat                -- "abcd"
```

### choosing

`cond (then) (else) if` runs one of two bodies, which must leave the same types. For a longer chain, `{(test) (branch) ... (branch)} if` runs the branch after the first test that holds, or the last branch when none does. Each test leaves the stack as it was, with an int on top.

```slap
({(dup 0 lt) (drop "negative")
  (dup 9 gt) (drop "big")
  (drop "small")} if) 'size let
12 size                      -- "big"
```

### tagged unions (sum types)

Tag a value with a symbol to create a sum type. `ok` and `no` are `'ok tag` and `'no tag`; a result is a value tagged `'ok` or `'no`.

```slap
-- creating tagged values
123 ok                          -- 123 'ok tagged
"oops" no                       -- "oops" 'no tagged
42 'custom tag                  -- 42 'custom tagged

-- pattern matching with case on a tagged value
123 'foo tag {'foo (1 plus) 'bar (2 mul)} case  -- 124
123 'zzz tag {'foo (1 plus) '_ (drop 0)} case   -- 0: '_ takes any other tag

-- monadic chaining with then/default
('d let 'n let
  d 0 eq ("division by zero" no) (n d div ok) if
) 'safe-div let

10 2 safe-div (3 mul ok) then -1 default   -- 15
10 0 safe-div (3 mul ok) then -1 default   -- -1
```

A `case` has a clause for every tag its value may carry, and the checker proves it at the case. A clause runs on its tag's payload. A last `'_` clause runs on the tagged value itself, for every tag the other clauses do not name. Without `'_`, every tag the value may carry needs a clause, and a value that may carry another tag is refused. A value whose tags are still open takes the clauses' tags as tags it may carry. So a word whose case has no `'_` takes only those tags, and a caller that passes another tag is refused at the call. A later case without `'_` need not name a tag that only a case added: `5 'b tag 'x let  x {'a (drop 1) '_ (drop 0)} case drop  x {'b (drop 1)} case` checks. A case may name `'ok` and `'no` beside other tags. A clause for a tag an open set in a signature does not name is refused: the caller picks that tag's payload. When the value's tags are already closed at the case, a clause that can never run is refused: one for a tag the value never carries, or a `'_` after a clause for every tag. A word's case may name a tag that one caller never passes, since another caller may pass it. A tag set in a signature's inputs, or in `must`'s or `pthen`'s, also takes a value whose cases ruled a tag out: `5 ok 'r let r {'ok (drop 1)} case drop r must` checks. A word whose body gives such an input back, where its outputs say every tag may be present, takes every tag present.

`then` runs its body on an `'ok` payload and passes anything else through; the body returns the next tagged value:

```slap
123 ok (1 plus ok) then (2 mul ok) then -1 default  -- 248
"fail" no (1 plus ok) then (2 mul ok) then -1 default  -- -1
```

### boxes (linear types)

Boxes wrap a value in a linear container that must be consumed exactly once.

```slap
42 box free                   -- box, then free it

42 box (21 mul) lend          -- the box, then 882: the body reads a copy
drop free

42 box (1 plus) mutate        -- the body replaces the contents
() lend 43 eq assert
free
```

Realistic example — a mutable counter:

```slap
{'count 0 'total 0} box
  ((1 plus) 'count edit) mutate
  ((1 plus) 'count edit) mutate
  ((100 plus) 'total edit) mutate
  () lend
  dup 'count at 2 eq assert
  'total at 100 eq assert
free
```

A box stays on the stack from `box` to `free`: it cannot be bound with `let`, stored in a list, record or dict, duplicated or dropped. `lend` and `mutate` give it back. The body of `lend`, as the body of `mutate`, leaves exactly one value. A socket from `tcp-listen`, `tcp-connect`, `tls-connect` or `tcp-accept` follows the same rules and ends with `tcp-close`.

## type system

All code is type-checked before it runs. Types are inferred, so a program needs no annotations. The checker unifies types, as ML and Haskell do; when it cannot prove a program safe, it refuses the program.

A body's type is its stack effect: `(1 plus)` takes an int and leaves an int, and the rest of the stack stays as it was. A word defined from a body is generic: `(dup) 'twin let` works on any value it can copy. A value bound with `let` has one type, so a body the program made runs at one stack depth.

### types

| Type | Value | In a signature |
|------|-------|----------------|
| int, float, symbol | `1` `1.5` `'a` | `int` `float` `sym` |
| list | `[1 2]` | `int 'list tag` |
| string | `"hi"` | `str` (a list of bytes) |
| body | `(1 plus)` | `[int] [int] fn` |
| record | `{'x 1}` | `dict "x" int insert rec` |
| tagged | `5 'n tag`, `5 ok`, `"e" no` | `dict "n" int insert "z" [] [] fn insert either` |
| dict | `dict` | `int 'dict tag` |
| box | `5 box` | `int 'box tag` |
| socket | `0 tcp-listen must` | `socket` |
| variable | | `'a var`, or `'a copy` when copyable |

A list takes one place on the stack at any length, so moving one costs the same for ten elements as for a million. An int or float takes 8 bytes, or one byte each while all are ints in 0-255, so a string is as large as its text. A list holds at most 1 GiB: `read` refuses a larger file.

Two things copy a list: `dup` (and `over`, which dups the value below), and looking up a name. A copy is whole, with every string, list and dict in it. `get` copies the one element it reads. A body that only reads something also gets its own copy: `lend`'s of a box's contents, `filter`'s of each element, `show`'s of the model at each frame, `of` copies the entry it finds, and `dict-entries` copies every entry of the dict it leaves. Everything else moves the list or writes it in place. So a name suits a small value, and a big list stays on the stack:

```slap
-- each lookup of 'xs copies the list, so this loop copies it 1000 times
0 1000 range 'xs let
0 0 (dup 1000 lt) ('i let xs i get must nip plus i 1 plus) while drop

-- the list stays on the stack: get reads it in place, and nothing copies
0 1000 range
0 0 (dup 1000 lt) ('i let 'sum-so-far let i get must sum-so-far plus i 1 plus) while drop nip
```

A signature is a promise for every type it allows, so `'a var 'list tag` means "a list of whatever element type the caller picks": a body that leaves an int list must say `int 'list tag`.

A tagged type lists each tag with its payload's type, as a record type lists each key with its value's type. `5 'n tag` and `"x" 'n tag` may appear in one program: each value's type says what its `'n` holds. `then`, `pthen`, `default` and `must` take a result, `dict "ok" 'a var insert "no" 'b var insert either`.

A type may contain itself through a tag payload that holds no body. Recursive data needs no declaration: `({'cons ('tl at len-l 1 plus) 'nil (drop 0)} case) 'len-l let` takes `dict "cons" dict "tl" 'a var insert "_" 'b var insert rec insert "nil" 'c copy insert either 'a as`, where `'a as` names the whole type inside itself. A body that takes the tagged value holding it is refused.

### ownership

A value is copyable unless it holds a box or a socket. Only a copyable value may be bound with `let`, duplicated, dropped, put in a list, record or dict, or left on the stack when the program ends. A body given to `each`, `filter`, `fold`, `edit`, `mutate` or `lend` sees only its input, not the stack below it. A type variable carries one bit: copyable or linear.

### types are values

A signature is two lists of types, the inputs then the outputs, bottom first. It is optional:

```slap
(2 mul) [int] [int] effect 'double let
(dup mul) [int] [int] effect 'square let
```

A signature can also come first, as `'name [ins] [outs] effect`; the body later bound to that name is checked against it. A word used before its definition, as in mutual recursion, needs one:

```slap
'triple [int] [int] effect
(3 mul) 'triple let
```

A type error prints each type in this notation, so a type copied from a message pastes into a signature. A type is an ordinary value, built by prelude words, so `[int str] len nip` is 2. The checker reads the two lists before `effect` as types, as `at` reads its key, and the program skips them when it runs. The type words:

- `int`, `float`, `sym`, `str` and `socket`.
- `'a var` is a type variable, and `'a copy` one that the body may copy or drop. One name is one variable in the whole signature.
- `T 'list tag`, `T 'dict tag` and `T 'box tag`.
- `[ins] [outs] fn` is a body type; `[] [] fn` takes and leaves nothing. A list that starts with `'s rest` names its stack's rest, and `'s sealed` names a rest the body may not reach; a body type names its rest in both lists or in neither. A body type without a named rest runs on the word's own stack below its declared inputs, so `(apply) [[] [int] fn] [int] effect` checks.
- A record type and a tag set are dicts of types: `dict "x" int insert rec` and `dict "ok" int insert "no" str insert either`. The key `"_"` holds an open rest: `dict "x" int insert "_" 'r var insert rec` is any record with `'x`. A key given twice is refused.
- `T 'l as` is a recursive type: `'l var` inside `T` is `T` itself. The name has a meaning only inside `T`, so a second use of the type is written whole, with a name of its own. `dict "cons" dict "hd" int insert "tl" 'l var insert rec insert "nil" [] [] fn insert either 'l as` is a list of ints.

The checker holds the body to the signature for every type the signature allows: `(2 mul) ['a var] ['a var] effect` is an error, because `2` makes the body int-only, and `(dup) ['a var] ['a var 'a var] effect` is an error, because `dup` needs a copyable value.

## prelude

Words every program has. Most are written in slap itself and loaded at startup (`PRELUDE` in slap.c); a few, such as `over`, `reverse`, `zip`, `tag` and `fail`, are C primitives.

### stack

| Word | Effect | Example |
|------|--------|---------|
| `over` | a b → a b a | `1 2 over` → `1 2 1` |
| `nip` | a b → b | `1 2 nip` → `2` |
| `rot` | a b c → b c a | `1 2 3 rot` → `2 3 1` |
| `not` | n → n==0 | `1 not` → `0` |
| `repeat` | x n f → f^n(x) | `1 10 (2 mul) repeat` → `1024` |

### arithmetic

| Word | Effect | Example |
|------|--------|---------|
| `inc` | int → int+1 | `5 inc` → `6` |
| `neg` | int → -int (`fneg` for floats) | `5 neg` → `-5` |
| `abs` | int → \|int\| | `-3 abs` → `3` |
| `sqr` | int → int\*int | `5 sqr` → `25` |
| `max` | a b → max | `3 5 max` → `5` |
| `min` | a b → min | `3 5 min` → `3` |
| `sign` | n → -1/0/1 | `-3 sign` → `-1` |
| `clamp` | n lo hi → clamped | `15 1 10 clamp` → `10` |

### comparison

| Word | Effect | Example |
|------|--------|---------|
| `neq` | a b → a!=b | `3 5 neq` → `1` |
| `gt` | a b → a>b | `5 3 gt` → `1` |
| `ge` | a b → a>=b | `3 3 ge` → `1` |
| `le` | a b → a<=b | `3 5 le` → `1` |

### list utilities

| Word | Effect | Example |
|------|--------|---------|
| `sum` | list → total | `[1 2 3] sum` → `6` |
| `first` | list → elem | `[1 2 3] first` → `1` |
| `last` | list → elem | `[1 2 3] last` → `3` |
| `member` | list val → bool | `[1 2 3] 2 member` → `1` |
| `couple` | a b → [a b] | `1 2 couple` → `[1 2]` |
| `flatten` | nested → flat | `[[1 2] [3 4]] flatten` → `[1 2 3 4]` |
| `reverse` | list → reversed | `[1 2 3] reverse` → `[3 2 1]` |

### structural utilities

| Word | Effect | Example |
|------|--------|---------|
| `zip` | a b → pairs | `[1 2] ["x" "y"] zip` → `[{'a 1 'b "x"} {'a 2 'b "y"}]` |

### tagged unions

| Word | Effect | Example |
|------|--------|---------|
| `ok` | x → x 'ok tagged | `42 ok` → `42 'ok tagged` |
| `no` | x → x 'no tagged | `"err" no` → `"err" 'no tagged` |
| `tag` | x 'sym → tagged | `1 'foo tag` → `1 'foo tagged` |
| `then` | tagged body → tagged | `42 ok (inc ok) then` → `43 'ok tagged` |
| `default` | tagged fallback → value | `42 ok -1 default` → `42` |
| `fail` | ..a text → ..b | `n "bad size" fail` ends the program with the text; any stack may follow |

### float math

| Word | Effect | Example |
|------|--------|---------|
| `fneg` | f → -f | `3.0 fneg` → `-3.0` |
| `fabs` | f → \|f\| | `-2.5 fabs` → `2.5` |
| `fgt` | a b → a>b | `3.0 2.0 fgt` → `1` |

### constants

| Word | Value |
|------|-------|
| `pi` | 3.14159265... |
| `tau` | 6.28318530... |

### time

Two clocks, because they answer different questions and neither substitutes for the other.

| Word | Effect | Example |
|------|--------|---------|
| `millis` | → milliseconds | `millis` → `1837402` |
| `datetime` | → record | `datetime 'hour at` → `19` |
| `calendar` | y m d → record | `2026 9 23 calendar 'weekday at` → `5` |

`millis` is monotonic and has no epoch — only differences between two reads mean anything. Use it for timing.

`datetime` is local wall clock, already broken down, as a record:

| field | range |
|-------|-------|
| `'year` | full, e.g. `2026` |
| `'month` | `0`–`11` |
| `'day` | `1`–`31` |
| `'hour` | `0`–`23` |
| `'minute` | `0`–`59` |
| `'second` | `0`–`60` (60 is a leap second) |
| `'weekday` | `0`–`6`, `0` = Sunday |
| `'yearday` | `0`–`365` |
| `'dst` | `0` or `1` |

`calendar` gives datetime's fields for a date at midnight. It has no timezone, so hour, minute, second and DST are 0. libc's `timegm` normalizes the date. Month 12 is January of the next year, and day 0 is the last day of the month before. So `y m 1 plus 0 calendar 'day at` counts the days in a month. A result outside the years 1900 to 9999 is an error: macOS's `timegm` refuses years before 1900, and four digits end at 9999. An input outside -10000000 to 10000000 is an error too.

Fields are broken down in C because day-of-week and DST need the timezone database, which a Slap program cannot reach.

### strings

String primitives plus library helpers. Strings are byte lists. Higher-level helpers (`int-str`, `str-join`, `crlf`) live in `examples/lib/strings.slap` — cat it with your program: `cat examples/lib/strings.slap myprog.slap | slap`.

| Word | Effect | Example |
|------|--------|---------|
| `str-find` | haystack needle → `index ok` or `none` | `"hello world" "world" str-find must` → `6` |
| `utf8-check` | str → `1 ok` or `offset no` | `[97 255] utf8-check` → `1 no`. Refuses overlong forms, surrogates, past U+10FFFF, truncation |
| `str-split` | str delim → list of substrings | `"a,b,c" "," str-split` → `["a" "b" "c"]` |

From `examples/lib/strings.slap`:

| Word | Effect | Example |
|------|--------|---------|
| `str-join` | parts sep → joined | `["a" "b" "c"] "," str-join` → `"a,b,c"` |
| `int-str` | n → decimal string | `42 int-str` → `"42"` |
| `crlf` | → `"\r\n"` as byte list | |

### bitwise and byte utilities

| Word | Effect | Example |
|------|--------|---------|
| `byte-mask` | n → n & 0xFF | `300 byte-mask` → `44` |
| `byte-bits` | byte → 8-bit list | `5 byte-bits` → `[0 0 0 0 0 1 0 1]` |
| `bits-byte` | 8-bit list → byte | `[0 0 0 0 0 1 0 1] bits-byte` → `5` |
| `chunks` | list n → sublists of size n | `[1 2 3 4 5 6] 2 chunks` → `[[1 2] [3 4] [5 6]]` |

### binary format codecs

Decoders/encoders for compact binary formats. These live in `examples/lib/` as loadable libraries (not prelude) — cat the file with your program: `cat examples/lib/icn.slap myprog.slap | ./slap`. `icn`, `chr`, `nmt`, `tga`, `gly` and `ufx` each pair a `*-decode` with a `*-encode` that round-trips the byte layout; `midi-encode` writes back what `midi-tracks` reads; `flac`, `mp3`, `wav` and `ulz` only decode. A decoder returns `value ok`, or `msg no` for input it cannot read, since its input comes from outside the program. `icn-decode` reads any byte list, so it returns the pixels with no tag. Useful for tile graphics, tilemaps, fonts, and lightweight compression.

| File | Format |
|------|--------|
| `examples/lib/icn.slap` | 1-bit 8×8 tiles |
| `examples/lib/chr.slap` | 2-bit 8×8 tiles (two planes) |
| `examples/lib/nmt.slap` | Nametable cells (addr + color per 3 bytes) |
| `examples/lib/tga.slap` | Uncompressed true-color TGA images whose first pixel is at the bottom left; `tga-encode` writes no ID field and a zero descriptor byte |
| `examples/lib/midi.slap` | `midi-decode` (`bytes -- {'division 'events} ok \| msg no`): a Standard MIDI File, format 0 or 1, as the events `render-midi` plays. It refuses what it cannot read exactly, naming the byte: `midi: a data byte at byte 23 has no running status`. `midi-events` turns five ints an event (tick status channel a b) into those events, for music a program writes. `midi-tracks` (`bytes -- {'format 'division 'tracks} ok \| msg no`) keeps the whole file: a track is a list of `{'tick 'status 'type 'data}`, the tick absolute, the status the full byte (channel messages, 240 and 247 sysex, 255 meta), the type the meta type (0 otherwise), the data the bytes after the status; running status comes out explicit and every event stays, FF 09 and the end-of-track included. `midi-encode` (`{'format 'division 'tracks} -- bytes`) writes it back with delta times, no running status, and an end-of-track event where a track lacks one; a record a program built wrong stops it, naming the field: `midi-encode: track 0, event 1: 'tick 3 is before the previous tick 5`. `midi-stretch` (`{'format 'division 'tracks} num den -- {'format 'division 'tracks}`) multiplies every tempo by num/den, rounded to nearest, so 3 2 plays 1.5 times as long; a file with no tempo at tick 0 in any track gets the default 500000 scaled, in track 0, and num and den above 1000000 stop it; a result outside 1-16777215 stops it, naming the track and tick: `midi-stretch: track 0, tick 480: tempo 9000000 times 3/1 is 27000000, outside 1-16777215` (requires `strings.slap`) |
| `examples/lib/flac.slap` | `flac-decode` (`bytes -- {'rate 'pcm} ok \| msg no`): a native FLAC file, mono or stereo, 1 to 32 bits a sample, byte for byte as dr_flac decoded it, which the suite holds as a hash of each test file's pcm. It checks each frame's CRCs and handles a damaged frame as dr_flac does; it refuses Ogg FLAC, more than 2 channels, and a file that decodes to fewer frames than its STREAMINFO gives: `flac: cut short: 4096 of 4410 frames` (requires `strings.slap`) |
| `examples/lib/mp3.slap` | `mp3-decode` (`bytes -- {'rate 'pcm} ok \| msg no`): MPEG-1, 2 and 2.5 layer III, as minimp3 (dr_mp3) decoded it: the same frames, each sample within 1 on a clean file, since it computes in 64-bit floats where minimp3 uses 32. It skips ID3 and APE tags (minimp3 lost the last frame before an APE tag) and the Xing/LAME frame and cuts the encoder's delay and padding. It refuses layers I and II: `mp3: layer 2 frame at byte 0; mp3-decode reads layer 3` (requires `strings.slap`) |
| `examples/lib/wav.slap` | `wav-decode` (`bytes -- {'rate 'pcm} ok \| msg no`): a RIFF WAVE file as the audio record `play` takes, 16-bit stereo, mono on both sides. It reads PCM of 8, 16, 24 or 32 bits and float of 32 or 64 bits, plain or extensible, and converts each sample as dr_wav does; a data chunk past the file's end gives what is left. It refuses the rest by name: `wav: 12-bit PCM; wav-decode reads 8, 16, 24 or 32 bits` (requires `strings.slap`) |
| `examples/lib/gly.slap` | ASCII-inline 1-bit glyphs |
| `examples/lib/ufx.slap` | Proportional bitmap fonts (requires `icn.slap`) |
| `examples/lib/ulz.slap` | LZ-compressed byte stream (decode only) |
| `examples/lib/ui.slap` | The sauce apps' font (`fonts/chicago12.uf2`) as runs of lit pixels per glyph (`RUNS`, `OFF`, widths `FW`), with `ascii`, `text-width` and `wrap-text` (requires `icn.slap` and `ufx.slap`) |
| `examples/lib/ui-sdl.slap` | `text` (`str x y color scale xmax --`) draws in ui.slap's font at an integer scale (requires `ui.slap` and `./slap-sdl`) |
| `examples/lib/parse.slap` | `parse-int`/`parse-exact`/`parse-spaces`/`parse-while`/`parse-until`, and `parse-port` (`str -- port ok \| msg no`): a whole string of digits from 1 to 65535 |
| `examples/lib/xml.slap` | Elm-style XML decoder (requires `strings.slap` for `int-str`) |
| `examples/lib/rss.slap` | RSS/Atom feed parser (requires `xml.slap`) |
| `examples/lib/json.slap` | Elm-style JSON decoder (requires `strings.slap` for `int-str`) |
| `examples/lib/cbor.slap` | CBOR (RFC 8949) decoder and encoder over byte lists (requires `strings.slap` for `int-str`) |
| `examples/lib/http.slap` | `parse-http` (requires `strings.slap` for `crlf`) |
| `examples/lib/strings.slap` | `crlf`, `lower`, `int-str`, `str-join`, `ends-with`, `arg-count`, `arg-bytes`, `stdout-write`, `say`, `is-missing`, `log-line`, `accept-loop`, `recv-until` |

`jd-run` and `xd-run` return `value ok`, or `msg no` for a syntax error as well as a shape error. A parse error names the byte offset from the start of the input and the byte found there: `json: expected , or ] in an array at byte 3, found '2'`. Neither library recurses per byte or per element. Nesting deeper than 256 levels is refused. `jd-run` refuses a leading zero (`0123`), a repeated key in one object, and a nonzero number that rounds to 0 or past the float range (`2e308`, `1e-400`; `0e999` is `0.0`); a float is one integer mantissa scaled once by a power of ten, so `0.3` equals the literal `0.3` (for up to 15 digits and a scale within 22; past that it is within a few ulps). `xd-run` refuses a repeated attribute name and a declared encoding other than UTF-8, US-ASCII, ISO-8859-1, latin1 or windows-1252 (any case; the last three all decode as windows-1252, as browsers decode them, so byte 0x93 is `“`; each byte from 0x80 becomes UTF-8 before parsing, so byte offsets in an error count the recoded text); the declaration is `<?xml` and white space, then version, encoding and standalone once each, and any other `<?xml...?>` is a processing instruction. `je-obj` dies on a repeated key, and `xml-render` dies on a repeated attribute name or a name the parser refuses. `jd-one-of` and `xd-one-of` list each alternative's error. `jd-maybe`, `xd-maybe` and `cd-maybe` give `none ok` when the field, child or attribute their decoder reads is missing, and pass every other failure through: on `{"a":"x"}`, `"a" jd-int jd-field jd-maybe` fails with `$.a: expected int, got string`. `xd-markup` gives an element's children as XML, trimmed: `<t>A <b>AT&amp;T</b></t>` gives `A <b>AT&amp;T</b>`, and `xml-unescape` decodes its entities to `A <b>AT&T</b>`. Attributes are `{'name 'value}` records, in a parsed element and in `xe-elem`; `je-obj` takes `{'name 'value}` records too. `je-value` writes back what `jd-run` reads with the decoder `(ok)`: the same values in the same key order, so a program can change one field and keep the rest. The text can differ: `1e2` comes back as `100.0`, and `-0` as `0`. `rss-parse` gives a feed `{'kind 'title 'link 'description 'items}` whose items are `{'title 'link 'summary 'published 'id}`. A field the feed may leave out is `value ok`, or none when it does. Titles, `'description` and `'summary` hold markup (`xd-markup`); `'link`, `'published` and `'id` hold text. An RSS channel needs a title and a link, and an Atom feed needs a title. `rss-parse` also reads RSS 1.0 (`<rdf:RDF>`, items beside the channel) as kind `"rss"`, with no `'published` or `'id`. `rss-to-xml` writes no element for a none field, except an empty `<link/>` for an RSS channel, which must have one, and gives `xml ok`, or `msg no` for a kind other than `"rss"` or `"atom"`, or a field that is not markup. `jd-str` decodes `\u` escapes, surrogate pairs included, to UTF-8 and refuses a raw control byte; `je-str` escapes every byte under 0x20, so anything it writes reads back.

`cbor.slap` reads and writes the CBOR the lofi apps store. It follows json: `cd-run` (`bytes dec -- value ok | msg no`) runs the decoders `cd-int`, `cd-float`, `cd-str`, `cd-bytes`, `cd-bool`, `cd-null`, `cd-value` (any value), `cd-list`, `cd-field`, `cd-map`, `cd-one-of`, `cd-maybe`, `cd-succeed` and `cd-fail`. A value is a tagged `'int`, `'float`, `'str` (text string), `'bytes`, `'bool`, `'null`, `'list` or `'map`; a map is a list of `{'key str 'value cv}` records and a key must be a text string. `ce-int`, `ce-float`, `ce-str`, `ce-bytes`, `ce-bool`, `ce-null`, `ce-list`, `ce-map` (a list of `{'name 'value}` records, as `je-obj`) and `ce-value` (any decoded value) give byte lists. The encoder writes the shortest head for each int and length, and a float is always float64 (`float-bits`). The decoder reads float16, float32 and float64, and refuses what the apps never write: tags, indefinite lengths, simple values other than false, true and null, an integer past the int64 range, a repeated map key and trailing bytes. A refusal is a `msg no` with the byte offset and the byte found: `cbor: tags are not supported at byte 0, found byte 192`. A length larger than the bytes that remain is refused before anything is built, and nesting past 256 levels is refused. Save and read back with `write` and `read`: `path value ce-value write must drop` and `path read must (ok) cd-run`.

### networking / http

Built on `tcp-connect`/`tcp-send`/`tcp-recv`/`tcp-close` primitives plus `parse-http` from `examples/lib/http.slap`. `tcp-recv` gives up to n bytes, and at most 64 KiB per call. `tcp-recv` gives `'no` after 30 s with no data, `tcp-send` gives `'no` when it has not sent everything after 30 s, and `tcp-connect` gives `'no` after 10 s. `tcp-accept` waits without a limit, and skips a client that resets before it is accepted. strings.slap's `accept-loop` (`..s server name (..s client -- ..s continue) -- ..s server`) hands each client to a body until it leaves 0; it logs a failed accept, such as no free file descriptor, and stops after 100 in a row. `tcp-listen` binds 127.0.0.1 only, so a client on another machine cannot reach a slap server. `tls-connect` (`host port -- socket ok | msg no`) opens a TLS 1.2+ connection and checks the certificate against the system's CA store (or the file `SSL_CERT_FILE` names) and the host name, or the IP address for an IP host, which sends no SNI. It checks no revocation (CRL or OCSP), and `SSL_CERT_FILE` and `SSL_CERT_DIR` replace the CA store; `tcp-send`, `tcp-recv` and `tcp-close` work on its socket, and `tcp-close` sends close_notify. Its 10 s cover the connect and the handshake. A refused certificate is `'no` with OpenSSL's reason: `tls-connect: expired.badssl.com:443: certificate verify failed: certificate has expired`. A peer that closes without close_notify makes `tcp-recv` give `'no` (`unexpected eof while reading`), since the data may be cut; `https-get` gives such a reply with `'whole 0` unless a Content-Length matches the body, so the caller decides; feed-app accepts it only when it parses as a feed. http.slap's `https-get` (`host path -- {'status 'headers 'body 'whole} ok | msg no`) sends an HTTP/1.0 GET with `User-Agent: slap` over it and reads until the server closes, at most 16 MiB. It follows up to 5 redirects (301, 302, 303, 307, 308) to an https URL or an absolute path on the same host, and refuses one to http://. It gives `'no` for a host or path with CR or LF, and for a 2xx reply with a Content-Length that is not the body's length in plain digits, a header name with a space, or a Transfer-Encoding header. A reply outside 2xx passes as it is, so the caller reports its status; `fetch.slap` takes `-s` for https.

| Word | Effect |
|------|--------|
| `parse-http` | raw response bytes → `{'status 'headers 'body} ok`, or `message no` (from `http.slap`) |

## SDL graphics

Build with `make slap-sdl`. Opens a borderless window at the size of the screen, with a canvas of one pixel per window point and 2-bit grayscale (4 shades: 0=black, 1=dark, 2=light, 3=white). The OS sets the window size, and no word changes it. The canvas starts cleared to 0. When you drag the window's edge, the canvas takes the new size and starts cleared to 0 again. The canvas exists once `show` starts, so `clear`, `pixel` or `fill-rect` before `show` is an error: draw in a handler or the render body. A program that draws for 640x480 fills only the top-left corner of a larger window, since `pixel` and `fill-rect` clip. Every SDL demo keeps the size from its `'resize` handler in its model and fills the window. `examples/gradient.slap` is the smallest example.

### primitives

| Word | Effect |
|------|--------|
| `play` | `{'rate 'pcm} play` — queue `'pcm` after what the speakers still play: 16-bit little-endian stereo frames at `'rate` Hz (8000-384000), so a track plays as its chunks decode. An empty `'pcm` stops them and empties the queue, whatever its `'rate`; a new `'rate` empties it too. Headless, it plays nothing |
| `queued` | `queued` — the bytes of `'pcm` the speakers have not yet taken; 0 once it has played, and always 0 headless |
| `clear` | Fill canvas with color (0-3); another color is an error |
| `pixel` | `x y color pixel` — set one pixel; color 0-3, a pixel off the canvas is clipped |
| `fill-rect` | `x y w h color fill-rect` — fill a rectangle; color 0-3, clipped to the canvas |
| `on` | `(handler) 'event on` — register event callback |
| `show` | `(render) show` — start event loop with render function |

### events

| Event | Stack on callback |
|-------|-------------------|
| `tick` | frame-count |
| `keydown` | SDL keycode |
| `keyup` | SDL keycode |
| `text` | str: typed text as UTF-8, with shift and the keyboard layout applied. A typed key sends `keydown` too, so a text field reads characters from `text` and enter, backspace and escape from `keydown`. A headless run sends none. |
| `mousedown` | x y |
| `mouseup` | x y |
| `mousemove` | x y |
| `resize` | w h: the canvas size. `show` runs it once before the first tick and again after each change. A headless run sends `640 480` once. |

### example: Game of Life (abridged)

```slap
160 'W let  120 'H let  W H mul 'N let  4 'S let

(
  -- the grid stays on the stack, since each lookup of a name would copy it.
  -- tally: (grid n x y -- grid n).  Add the cell at (x, y), which wraps, to n.
  ('y let 'x let 'n let
    y H plus H mod W mul  x W plus W mod  plus get must n plus) 'tally let
  ('cy let 'cx let
    0
    cx 1 sub cy 1 sub tally
    cx       cy 1 sub tally
    cx 1 plus cy 1 sub tally
    cx 1 sub cy       tally
    cx 1 plus cy       tally
    cx 1 sub cy 1 plus tally
    cx       cy 1 plus tally
    cx 1 plus cy 1 plus tally
  ) 'neighbors let
  [] swap 0
  (dup N lt) (
    'i let
    i W divmod neighbors 'n let
    i get must 1 eq n 2 eq and  n 3 eq  or 'live let
    (live push) dip i 1 plus
  ) while drop drop
) 'step let

[] N (2 random push) repeat

(drop step) 'tick on
(0 clear
  0 (dup N lt) (
    'i let
    i get must 1 eq (i W mod S mul  i W div S mul  S S 3 fill-rect) () if
    i 1 plus
  ) while drop drop
) show
```

## examples

[Project Euler](https://projecteuler.net/) solutions in `examples/euler/`:

```slap
-- Euler #1: sum of multiples of 3 or 5 below 1000
1 1000 range
  (dup 3 mod 0 eq swap 5 mod 0 eq or) filter
  sum
print  -- 233168
```

```slap
-- Euler #6: sum-square difference for 1-100
1 101 range dup
(sqr) each sum 'sum-of-sq let
sum sqr 'sq-of-sum let
sq-of-sum sum-of-sq sub print  -- 25164150
```

Interactive SDL demos in `examples/`:

| File | Description |
|------|-------------|
| `life.slap` | Conway's Game of Life with mouse drawing |
| `flock.slap` | Boids flocking with mouse attraction and predator |
| `ant.slap` | Langton's ant cellular automaton |
| `snake.slap` | Snake game with arrow key controls |
| `chip8.slap` | CHIP-8 emulator: runs real ROMs, 16-key hex keypad, sound-timer border flash |
| `uxn.slap` | Uxn/Varvara emulator: full 32-opcode CPU with all mode flags, System/Console/Screen/Controller/Mouse |
| `maze.slap` | Aldous-Broder maze generation and a BFS solve, both on one flat int list |
| `raycast.slap` | Grid raycaster: DDA per screen column, wall slices drawn as `fill-rect`s; past 640 columns, one ray covers a strip of columns |
| `zoom.slap` | Mandelbrot zoom in to 1e5 and back out: reuses the last keyframe's rows and columns, guesses smooth gaps, tweens between keyframes, 8x8 Bayer dither |
| `dots.slap`, `fish.slap`, `gradient.slap` | More graphics demos |

`chip8`, `uxn`, `maze`, `raycast`, `zoom` and the `*-app` programs each come in two files: `x.slap` holds the machine and its self-test, and `x-sdl.slap` holds the window, keys and drawing. `on` and `show` run only at the top level, and no word ends a program early, so the shell is a separate file.

```bash
make slap-sdl
cat examples/chip8.slap examples/chip8-sdl.slap | ./slap-sdl roms/pong.ch8   # or no arg for the built-in demo ROM
./slap --headless < examples/chip8.slap                                      # run the opcode self-test (no SDL needed)
cat examples/uxn.slap examples/uxn-sdl.slap | ./slap-sdl game.rom            # likewise for the uxn emulator
cat examples/zoom.slap examples/zoom-sdl.slap | ./slap-sdl                   # the Mandelbrot zoom
cat examples/lib/{strings,http,xml,rss,cbor,icn,ufx,ui}.slap examples/feed-app.slap examples/lib/ui-sdl.slap examples/feed-app-sdl.slap \
  | ./slap-sdl state.cbor github.com /surprisetalk/slap/commits/main.atom      # the feed reader
```

The whole machine of `chip8.slap` is one record on the stack: 4 KB of memory, the registers, the call stack, the keypad and the 64×32 display, with no boxes. `(byte addr put must) 'mem edit` writes one element in place, so the cost of a `cycle` does not depend on how big the machine is. The full opcode set (including the COSMAC shift/`FX55`/`FX65` quirks and `DXYN` sprite collision) is covered by an in-language self-test that runs on the plain terminal build.

`uxn.slap` keeps its machine in one flat int list instead, as its memory, stacks and devices share helpers that take an address: 219935 cells holding uxn's full 64 KB address space, both 256-byte stacks, the device page, and two 320×240 screen layers. All 32 base opcodes are written once each — keep, return and short modes are handled by six state cells set during decode, so one `ADD` body serves all eight encodings. Varvara pixels are already 2-bit palette indices, which is exactly the canvas depth, so nothing is lost but hue; the palette is mapped by *rank* rather than absolute luminance so that four shades of one colour stay distinguishable. Audio and File are stubbed — the file header says why.

It is checked against another implementation rather than only against itself. `./slap --headless game.rom [frames] < examples/uxn.slap` boots a ROM with no window and writes the composited canvas to stdout as one palette index per pixel, with the four palette entries on a `PAL` line. Run against the nine ROMs in [mkeeter/raven](https://github.com/mkeeter/raven)'s snapshot suite — each at its own resolution, since the canvas geometry is six constants — eight match raven's reference renders **pixel for pixel**, including `screen_blending` (every blend mode × depth × flip) and `mandelbrot` (108864 pixels of pure integer arithmetic). The ninth, `piano`, differs by 22 pixels: an audio level meter, which is the missing Audio device showing through.

`make test-uxn-refs` runs that comparison. It is kept out of `make test` because it downloads the ROMs and reference renders from GitHub and the suite has to work offline; they are cached under `tests/.uxn-refs/`, so only the first run needs network. Run it after any change to the Screen path: uxn.slap's own self-test once passed while three real Screen bugs were live.

`make test-uxn-sweep` renders each ROM at 1, 60 and 120 frames and checks that static ROMs stay byte-identical and animated ones keep moving. That separates a ROM that is right from one that is right *at exactly 60* because two errors cancelled there.

`make bench-uxn` reports uxn instructions per second on `screen.rom` (pixel-exact, so it times correct work) and `drool.rom` (no reference render).

App demos (terminal build):

| File | Description |
|------|-------------|
| `wiki.slap` | HTTP wiki server: browse, edit, and link pages stored as flat text files |
| `kv-server.slap` + `kv-client.slap` | Persistent key/value store over TCP with a one-shot CLI client; the store holds at most 1,000,000 bytes of snapshot |
| `serve.slap` | Static file HTTP server: directory listings, MIME by extension, path-traversal refusal |
| `fetch.slap` | A small curl. Builds an HTTP/1.0 request and reads the reply with `parse-http` |
| `feed.slap` | RSS 2.0 and Atom reader — the consumer for `xml.slap` and `rss.slap` |
| `feed-app.slap` | Fullscreen feed reader, sauce's first app: fetches each feed with `https-get`; j/k or the arrows move and scroll, enter opens an item and marks it read in a CBOR state file (merged with the file on each write), escape goes back, closing the window quits. Run it from the repo root (it reads `fonts/chicago12.uf2`). A feed or state file that cannot be read stops it at startup. It keeps the first 4 KiB of each summary, whose HTML tags show as text |
| `clock-app.slap` | Fullscreen clock, sauce's second app: the local time as large as the window allows, the date under it, and a stopwatch that space starts and stops and r sets to zero. The stopwatch line shows once it runs. Run it from the repo root: `cat examples/lib/{strings,icn,ufx,ui}.slap examples/clock-app.slap examples/lib/ui-sdl.slap examples/clock-app-sdl.slap \| ./slap-sdl` |
| `cal-app.slap` | Fullscreen calendar: a month as six weeks from Sunday, today on dark grey, the chosen day inverted, and a bar under each day with events. The chosen day's events list under the grid, the last ones that fit. h l or the left and right arrows move a day, j k or down and up a week, n p a month (to the same day, or the month's last), and t goes back to today. Enter starts an event: type its text, then enter adds it and escape drops it. x deletes the chosen day's last event. Each change rewrites the events file, a CBOR map `{"events": [{"y", "m" (1-12), "d", "text"}]}`; a missing file starts empty, a file that does not decode stops the app, and a save drops any key the app does not read. Run it from the repo root: `cat examples/lib/{strings,cbor,icn,ufx,ui}.slap examples/cal-app.slap examples/lib/ui-sdl.slap examples/cal-app-sdl.slap \| ./slap-sdl events.cbor` |
| `book-app.slap` | Fullscreen reader for a text file: a page at a time in a centred column, with how far through the book the page starts. Each line of the file is a paragraph. Space, l, j, the right and down arrows and page down turn a page on; b, h, k, left, up and page up turn back; g goes to the start. The state file keeps the book read last and the place in each book, as a paragraph and a word, so a resized window keeps the place. With no book named, it opens the book read last. A place past the book's end stops the app, since the book changed. A save drops any key the app does not read, and two windows on one state file each keep only their own book's place. Run it from the repo root: `cat examples/lib/{strings,cbor,icn,ufx,ui}.slap examples/book-app.slap examples/lib/ui-sdl.slap examples/book-app-sdl.slap \| ./slap-sdl state.cbor book.txt` |
| `audio-app.slap` | Fullscreen audio player for a directory: its `.mp3`, `.flac` and `.wav` files in byte order, the highlight inverted and the playing track on dark grey, and the place under them. j k or down and up move the highlight, enter plays it from its start, and space pauses and plays. A track plays to its end, then the next; after the last, it stops at the first. With no directory named, it opens the directory played last, at its track and place. The state file, a CBOR map `{"dir", "track", "ms"}`, is written on each pause and track and each 10 s of play; a track the directory no longer holds stops the app. A track that does not load shows its message and stays paused. A track streams through wav.slap, flac.slap or mp3.slap: each tick decodes one chunk into `play` while under a second of audio is queued, and resuming reads the file and seeks to the place. A chunk that fails shows its message and stops the track there. An MP3 shows no length, since it gives none. Run it from the repo root: `cat examples/lib/{strings,cbor,icn,ufx,ui,wav,flac,mp3}.slap examples/audio-app.slap examples/lib/ui-sdl.slap examples/audio-app-sdl.slap \| ./slap-sdl state.cbor ~/Music/album` |
| `midi-app.slap` | MIDI bouncer: it opens one `.mid` and lists each channel with its program number and note count. b renders every channel on the one SoundFont in the state file with `render-midi` and writes `NAME.wav` beside `NAME.mid` (44.1 kHz, 16-bit, stereo); the status line shows the WAV and its length, or why there is none. A bounce blocks the window until it ends. A missing file, a missing font or a `render-midi` refusal shows its message in the window; no font is ever assumed. With no file named, it opens the file opened last. The state file, a CBOR map `{"mid", "font"}`, is written at startup; a font on the command line replaces the kept one. Run it from the repo root: `cat examples/lib/{strings,cbor,icn,ufx,ui,midi}.slap examples/midi-app.slap examples/lib/ui-sdl.slap examples/midi-app-sdl.slap \| ./slap-sdl state.cbor song.mid font.sf2` |
| `todo.slap` | Todo list in a JSON file, decoded with `jd-*` and written with `je-*` |
| `banner.slap` | Text as ASCII art from a real `.uf1` bitmap font, via `icn.slap` |
| `plasma.slap` | Writes a 24-bit TGA. Float-only: there is no `sin`, so it builds one |
| `lua.slap` | A Lua interpreter for pico8's dialect, numbers in 16.16 fixed point: `cat examples/lib/strings.slap examples/lua.slap \| ./slap prog.lua`. It compiles to a flat int bytecode list and steps it in a `while` loop, and runs statements, functions, closures and tables (`pairs` goes in the order keys were first set). Given a `.p8` cart and a frame count, it runs `_init`, then `_update60` or `_update` and `_draw` per frame, and prints the screen as 128 lines of 128 hex digits; `lua-sdl.slap` shows a cart in a window. The drawing API follows zepto8, which matches pico8 pixel for pixel; there is no audio, no `peek`/`poke` and no metatables, and a call to one of those dies naming it. A `.lua` file with a line `-- script: lua` is a tic80 cart: with a frame count it runs the main chunk, then `TIC()` once per frame, and prints the 240x136 screen as 136 lines of 240 hex digits (`trace` lines come first). tic80 has its own API table, not pico8's: `cls pix rect rectb circ circb line tri time trace btn btnp peek poke`, which follow TIC-80 v1.1.2837's core pixel for pixel; `btn` is always false and RAM holds only the palette (sweetie16, 48 bytes at 0x3FC0, `peek`/`poke`). Numbers stay 16.16, so `time()` wraps at 32768 ms; `//` is refused; there is no `print`, sprites, map, sound, `clip`, `elli`, `trib`, `ttri` or mouse, and a call to one of those dies naming it; `math` is nil, so indexing it dies; `peek` and `poke` take 8 bits only; a draw call with a non-number argument dies as TIC-80 does. `tests/run_lua.py` diffs Lua programs against the system `lua`, pico8 carts against zepto8's renders and tic80 carts against TIC-80's (`tests/tic80/build.sh` builds the dumper on pc, `tests/tic80/refs.sh` remakes the refs) |

```bash
cat examples/lib/strings.slap examples/lib/parse.slap examples/wiki.slap | ./slap 8080 examples/wiki-pages
# then open http://localhost:8080/
```

The wiki serves one blocking connection at a time (HTTP/1.0, connection-close), parses requests with `parse.slap` combinators, escapes all user content, and rejects page names that could escape the pages directory. `[PageName]` in a page body becomes a link.

```bash
# terminal 1: start the store (port, snapshot file)
cat examples/lib/strings.slap examples/lib/parse.slap examples/kv-server.slap | ./slap 4321 kv.snap
# terminal 2: talk to it
cat examples/lib/strings.slap examples/lib/parse.slap examples/kv-client.slap | ./slap 4321 set greeting hello world
cat examples/lib/strings.slap examples/lib/parse.slap examples/kv-client.slap | ./slap 4321 get greeting   # -> VALUE hello world
```

```bash
# a static file server, and the repo's own client fetching from it
cat examples/lib/strings.slap examples/lib/parse.slap examples/serve.slap | ./slap 8080 .
cat examples/lib/strings.slap examples/lib/parse.slap examples/lib/http.slap examples/fetch.slap | ./slap 127.0.0.1 8080 /readme.md -i

# an RSS/Atom digest, and a todo list in JSON
cat examples/lib/strings.slap examples/lib/xml.slap \
    examples/lib/rss.slap examples/feed.slap | ./slap examples/feeds/sample.xml
cat examples/lib/strings.slap examples/lib/parse.slap examples/lib/json.slap \
    examples/todo.slap | ./slap todo.json add buy milk

# a bitmap font as ASCII art, and a plasma written out as a real TGA
cat examples/lib/strings.slap examples/lib/icn.slap examples/banner.slap | ./slap SLAP
cat examples/lib/strings.slap examples/lib/parse.slap examples/lib/tga.slap \
    examples/plasma.slap | ./slap plasma.tga 64
```

Coreutils in `examples/utils/`: `cat`, `wc`, `head` (10 lines), `grep` (a fixed string, like `grep -F`), `uniq` and `sort` (byte order, like `LC_ALL=C sort`). Each reads the file named by its argument (grep takes a pattern, then a file), because the program itself arrives on stdin, and refuses any other number of arguments. `tests/run_utils.py` diffs each one against the system tool, and `.githooks/pre-push` times `sort.slap` on 20,000 lines.

```bash
cat examples/lib/strings.slap examples/utils/sort.slap | ./slap words.txt
cat examples/lib/strings.slap examples/utils/grep.slap | ./slap needle words.txt
```

`serve.slap` decodes the request target before testing it, so `%2e%2e` and `..` are the same string by the time the rule sees them, and the rule is a byte allowlist rather than a denylist. `parse-http` reads only a *response* and gives `'no` for a request line, so both servers here parse requests by hand.

The store keeps its data in a dict threaded on the stack and persists to a flat `key<TAB>value` snapshot on `SAVE`/`SHUTDOWN`. The protocol is one LF-terminated command per connection (`SET`/`GET`/`DEL`/`KEYS`/`SAVE`/`PING`/`SHUTDOWN`); malformed input, dead peers, and an unwritable snapshot are all reported without taking the single-threaded server down, while a corrupt snapshot is refused loudly at boot rather than silently pruned.

## libraries

Slap has no import statement. A program is whatever you pipe into `slap`, so you compose files by concatenating them:

```bash
cat lib.slap main.slap | slap
```

Order matters — definitions must appear before use. This works for remote libraries too:

```bash
curl -s https://example.com/lib.slap | cat - main.slap | slap
```

Or pre-fetch and cache:

```bash
curl -so lib.slap https://example.com/lib.slap
cat lib.slap main.slap | slap
```

## what the type system catches

The checker runs on the prelude and the program before anything executes. It refuses:

**Types**
- A word given a value of the wrong type: `"a" 1 plus`.
- `at`, `into` or `edit` on a key the record may lack. The checker follows records through `let`, stack words, calls, branches, loops, lists and tag payloads.
- A list whose values differ in type, and `if` branches or `case` clauses that leave different types.
- Two payload types for one tag in one type, as in `[5 'n tag "x" 'n tag]`.
- A type that contains itself through a body, as when a body takes the tagged value that holds it.
- A `case` that may meet a tag no clause names, unless a last `'_` clause takes it, and a clause that can never run on a value whose tags are closed at the case. The checker infers which tags a value can carry from `ok`, `no`, `'x tag`, `then`, `pthen`, declared `either` types and the other cases on it.
- A body that breaks its declared signature for some type the signature allows.
- Code that takes more values than the stack holds.
- A word used before its definition without `'name [ins] [outs] effect`, and a declared word never defined.
- A name used where it is not bound. Names are lexical: a body sees the names bound where it is written, and never a caller's.

**Ownership**
- A box or socket that is bound, duplicated, dropped, stored in a container, or left at the end.
- A body given to `each`, `filter`, `fold`, `edit`, `mutate` or `lend` that reaches below its input.

**Literals**
- A `[...]` or `{...}` literal is built each time the program reaches it: `3 'x let [x x plus]` is `[6]`, and `{'x x}` is `{'x 3}`. Its code starts on an empty stack, so it cannot take values from below the literal, and a name it binds is its own.
- A `{...}` literal is a record: each value follows its `'key`, and `{}` is the empty record. For code that pushes values, write a body: `(1 2)`. Right before `case`, a `{...}` literal is a clause list of `'tag (body)` pairs: write `(drop 1)`, not `1`. Right before `if`, it is a list of tests and branches.

**What it does *not* catch**
- Division by zero, an index the program computes that is out of bounds for `get` or `put`, and `must` on a `'no` (runtime errors with a message).
- Recursion depth, memory limits, and other runtime resource exhaustion.

## testing

```bash
make test             # everything, in parallel, in a few seconds; it fails past 10 s
make test-slow        # the TCP timeout tests
.githooks/pre-push    # the slowest Euler problems, CPU budgets, the audio app in real time, then the network checks
make status           # the network checks the last pre-push stored; 1.0 is the minimum pass
```

`tests/expect.slap` holds the assertions, `tests/errors.slap` every error a program can hit (each case names the message it must print), and `tests/run_*.py` drive the apps from outside: servers over real sockets, CLIs against real files, codecs against their file formats. `tests/suite.py` runs them all, and also runs each `slap` sample in this readme, checks that each file the docs name exists, and compiles `slap.c` with no warnings.

Where SDL2 is installed, `make test` builds `slap-sdl` too and runs each SDL demo headless. Without SDL2 it only type-checks the demos, and its step "slap-sdl builds" fails until SDL2 is installed.

`.githooks/pre-commit` runs gitleaks, shellcheck and `make test` before each commit. `.githooks/pre-push` runs before each `jj push`. Its slowest Euler problems, CPU budgets and the audio app's real-time run fail the push. Its network checks (`https-get` against example.com, the feed app against GitHub's feed of this repo) go to `.status.json` with the commit they graded. `make status` prints them, and it fails when they graded a commit other than origin/main. snitch runs `make status` each hour. The hooks need jj, gitleaks and shellcheck on PATH. Enable them once per clone:

```bash
git config core.hooksPath .githooks
```

## building

Requires a C99 compiler, `-lm` and OpenSSL (for `tls-connect`; `pkg-config openssl` finds it). The graphics build also needs SDL2, and the WASM build needs neither OpenSSL nor sockets.

```bash
make slap          # terminal interpreter
make slap-sdl      # SDL2 graphics build (requires SDL2)
make slap-wasm FILE=examples/life.slap  # Emscripten/WASM build (requires emcc)
make clean         # remove binaries and generated pages
```

`slap-wasm` writes `<name>.html`, `<name>.js`, and `<name>.wasm`, wrapping the program in `shell.html` (a canvas the size of the browser viewport; `SLAP_NAME` is substituted with the program name). It needs `emcc` on `PATH` — `brew install emscripten`, or install [emsdk](https://emscripten.org/docs/getting_started/downloads.html).

The build passes `-sGROWABLE_ARRAYBUFFERS=0`. With `ALLOW_MEMORY_GROWTH`, emscripten ≥6 backs the heap with a resizable `ArrayBuffer`, and browsers' `TextDecoder.decode()` rejects those — startup throws and the canvas stays blank.

## design notes

- Group borrowing (Valen, verdagon.dev/blog/valen-group-borrowing): decline. Example: `0 (dup xs len lt) (...) while` copies the bound list `xs` at each lookup, so the loop is O(n²); a reference that carries its path (`xs[]`) would copy nothing. Choice: keep value semantics, and read a list on the stack in place (`i get` leaves the list). Alternative: adopt it. It costs about 750 lines of checker and runtime (a reference kind, a write effect on every `TYPES` signature, references that survive the `memmove` of a run) and four new messages.
- Goose's array kinds (aardappel.github.io/goose): take neither an exact nor a least length; keep a read-only `view` in reserve. Example: `examples/uxn.slap` cuts its `BGL` and `FGL` layers out of its state with `drop-n` and `take-n`, each of which copies; `BG-B SCR-N view` would borrow it and copy nothing (today: `unknown word 'view'`). A view lives under the box rule (never bound, stored or duplicated), which does the job of Goose's slice root without lifetime inference. Choice: build nothing until a timing shows a cut dominates a frame; no example does today. Alternatives: an exact length `T[k]` costs arithmetic for `push`, `cat`, `take-n` and `drop-n`, and refuses two branches that leave lists of different lengths, and a least length costs a second kind of variable in the checker; a slice that can be bound costs a lifetime analysis the size of `ty_taint`.
- `NOTE:` Goose's stable references ("growth preserves references"): decline. Example: `items.push(...)` in Goose returns a reference that a million later pushes leave valid; slap has no references, so a push has nothing to break, and `push` already grows a list's block in place. Alternative: references into a list. It costs the root and lifetime analysis that `view` avoids, for a bug that values cannot have.
- `NOTE:` An int's type carries no range, so `'keys at vx 15 band get must nip` keeps its `must`. Most computed indexes in `examples/` come from file bytes, a token stream or a program counter, which no range describes; about one in nine comes from `band`, `mod` or a `range`. A list's type holds no length either (a `NOTE:` in slap.c says why). Alternatives: a range on each int type costs a rule for each arithmetic word and a second kind of bound to keep sound; Goose's index types (`u32 in nodes`) cost a type that names a binding. A loop that visits a list in order needs neither: use `each`, `fold` with the index as its accumulator, or `zip` for two lists.
- Files compose by `cat`, and an unknown word names its library: `unknown word 'int-str': examples/lib/strings.slap defines it; cat that file before the file that uses it`. On the error path only, slap looks for `'int-str let` in `examples/lib/*.slap` under the working directory, about 30 lines at the unknown-word site; anywhere else the message stays as it is. Alternatives: bundles, a make rule per program that writes `bin/<app>.slap`, cost about 12 rules, an ignored directory, bundles gone stale after a library edit, and errors that point into the bundle; a registry with qualified calls (`strings.int-str`) costs a namespace in the lexer, checker and frames, an import form outside the file, and a rename of every call.
- `NOTE:` `len` and `get` leave the list under what they read, so a read copies nothing but the element: `len 'n let 3 get must 'x let` reads a list twice with no `dup`. Alternative: reads that consume the list, with a checker rule that lends a bound list to a later `get`. It read a name as cheaply as the stack, but it hid which lookups copy.
- `NOTE:` `dup` and a name copy, and nothing else does. Alternative: share a list's block, count its holders and copy on the first write to a shared one. A name is then as cheap as the stack, but whether a `put` copies a million elements depends on who else holds the list, which no line of the program shows. The cost of this choice: a program that reads a big list by name is slow until its list moves to the stack.
- `play` takes any rate in its record, and SDL converts it. Alternative: 44.1 kHz only, as the first plan said. It costs a resampler in each decoder, or tracks at 48 kHz refused.
- `calendar` is a primitive over libc's `timegm`, so the language core grows by one word and two feature macros (`_DEFAULT_SOURCE`, `_DARWIN_C_SOURCE`) for cal. It counts only the years 1900 to 9999, since macOS's `timegm` refuses earlier years. Alternative: Hinnant's `days_from_civil` written in slap, with no core change and any year. It costs date arithmetic written by hand, where `timegm` is the established routine.
- The apps' font is two libraries: `ui.slap` measures and wraps text, and `ui-sdl.slap` draws it. `fill-rect` in ui.slap would stop its self-test and the apps' self-tests in the terminal build. Alternative: one library, with the self-tests run only in `./slap-sdl --headless`. It costs the self-tests on machines without SDL2.
- `NOTE:` Audio streams: a decoder library gives a track in chunks, and `play` queues each after the last, so a track sounds once its header is read. Example, the first chunk of a WAV:

  ```
  "song.wav" read must wav-open must wav-next must   -- bytes dec pcm
  ```

  `X-open` (`bytes -- bytes res`), `X-next` (`bytes dec -- bytes dec chunk`) and `X-seek` (`bytes dec frame -- bytes dec`) keep the file's bytes apart from the decoder's small state. `X-decode` gives the whole file as one chunk. The audio app keeps `bytes dec m` on the stack under `show`, the small model on top, since `show` copies the top for each frame; resume reads the file again and seeks. Alternative: decode the whole track before it plays. It costs the wait: a 5-minute MP3 takes about 60 s of CPU in mp3.slap.

## Internals

### Shell

With a TTY on stdin and no `--check`, `./slap` is a shell (`shell`): each line is checked after the lines it accepted (the checker runs again over the whole history; `infer_program` resets its state on entry and skips the end-of-program copy rule), then the line alone runs in the global frame. A failed line is discarded: `die` longjmps back, the stack returns from a deep copy taken after the last kept line, the global frame is trimmed to its old count, which undoes the line's bindings because names are never rebound, and the `on` handlers it registered are dropped, since the checker no longer sees them. A line that leaves a stack nested too deep to copy fails too. During a line `tcp-close` closes a socket the line opened, and only notes one from an earlier line (`shell_sock`); a kept line closes those, and a discarded one closes the sockets it opened and still holds. A discarded line stays in the history as an empty line, so line numbers match what was typed. `--check` type-checks and stops. `--headless` gives `show` no window: it sends `'resize` 640 480 once, then runs the tick handlers and the render body each frame until a handler fails. `--profile` prints folded stacks (`word;word nanoseconds`) to stderr at exit.

### Test fixtures

- `tests/audio/` holds a 0.1 s tone as WAV, FLAC and MP3 (the FLAC decodes to the WAV's bytes) and a mono 48 kHz FLAC; `pizzicato.sf2` is Florestan Pizzicato (public domain), a font with one preset, 45, so render-midi's tests can ask for one it lacks. The audio app's headless run plays that directory; `bad/` beside them holds files the app refuses, out of its sight, since a directory is no track. `play` never sounds in a test: headless it plays nothing, and the suite's real-path check runs SDL's dummy driver. The midi app's headless run writes a one-note `.mid` into the scratch directory, presses b, and checks the WAV beside it against `pizzicato.sf2`.

### Architecture

- **Lexer** turns source into tokens. Each bracket token records the offset to its partner (`span`), so nothing scans for matches. String literals are UTF-8 bytes.
- **Checker** (`infer_program`) runs over the prelude and the program before anything executes. A type is a term in one pool (`Ty`); a string literal's and `str`'s `K_LIST` carries `sym` = 1, which `ty_unify` ignores and messages print as `str` (any other int list prints `int 'list tag`); `ty_unify` binds variables with union-find, and a structural link waits until the whole chain unifies (`ty_links`). Kinds: values (`K_INT` to `K_TAG`), stacks (`K_SVAR`, `K_SNIL`, `K_SCONS`), rows (`K_RVAR`, `K_RNIL`, `K_REXT`) and labels (`K_LSYM`, a key or a tag). A record (`K_REC`) and a tagged type (`K_TAG`) each hold a row: a record's fields are its keys' value types, a tagged type's are its tags' payload types (`ty_row_tag` says which, for messages). A body is `K_FN`, from the stack it takes to the stack it leaves. A signature is `[ins] [outs] effect`: two lists of type values that the prelude's type words build (`int`, `'a var`, `T 'list tag`, `[ins] [outs] fn`, a dict of types with `rec` or `either`, `T 'l as`). `ty_list` reads them as postfix code without running them, and the runtime skips them. `TYPES` holds the primitives' types in the same notation, as `'name [ins] [outs]`; the prelude's words are inferred like the program's. Messages print types in the same notation (`ty_show`), each body type with its rest named, so a printed type pastes into a signature. Levels decide generalization: a word defined from a body written in place is generic, a value is not, so a body bound with `let` runs at one stack depth. A signature is rigid (`ty_rigid`), and a variable that would escape its scope is an error (`ty_occurs` returns 2). In a program's signature, a body type without `'s rest` runs on the rest of the list it sits in (`ty_fn_lists`, `inherit`); in `TYPES` it gets a fresh rest. Each recursive call gets a fresh stack rest, made at its word's level (`ty_rec`). `'ok` and `'no` are ordinary tags; a result is `dict "ok" 'a var insert "no" 'b var insert either`, closed. `case` takes only its clauses, and `ty_case` proves coverage at the case: the clause tags, each with a fresh payload, form a row that the value unifies with. Without a last `'_` clause the row is closed (`K_RNIL` tail), which refuses a tag with no clause and a clause for a tag the value never carries. With `'_` it is open, so a signature's rigid open row refuses a clause for a tag it does not name: the caller picks that payload. A tag's label holds its presence (`ty_presence`): `K_PRESENT` from `tag` and from the outputs of a signature or `TYPES`, a variable from a case clause or from their inputs (`ty_list`'s `in`), so an input takes a value whose cases closed a tag absent. A signature's input presence is rigid while its body is checked: a case that drops the tag is refused, and meeting `K_PRESENT` makes it `K_PRESENT`, in the signature too. A closed row makes a variable `K_ABSENT` rather than refuse it, so a case never forces its clause tags on a later case; an absent tag's payload is never unified, and `K_PRESENT` meeting `K_ABSENT` is refused. On a set closed at the case, a clause for a tag the set lacks, or a `'_` after a clause for every tag, is refused as dead. A type may contain itself only through a tag payload that holds no body: `ty_occurs` follows each path's crossings, and refuses an occurrence that crosses no `K_TAG` or crosses a `K_FN`. Walks over types tolerate cycles: `ty_unify_chain` treats a pair of tagged types met again inside itself as unified (`ty_tag_pairs`), `ty_copy` records a tagged type's copy before its parts and copies it only when `ty_reaches` finds what changes, and `ty_show` prints a type met again on its own path as a name bound with `as`. A type variable carries one bit, `copy` (`P_COPY`), which is ownership. `plus sub mul div lt sort` take ints and `fplus fsub fmul fdiv flt` take floats; each f-word runs its int word's primitive, since the runtime tells int from float by tag. Ownership: `TYPES` asks for it where a primitive drops or duplicates a value or a container holds one, and `let`, literals, `show` and the program's last stack ask for it too. No word ends a program early: a word that holds a box aside while it runs a caller's body cannot see an exit inside that body, so the box would leak. `show` exits when its window closes, so it asks copy of the whole stack. The stack below the bodies of `each`, `filter`, `fold`, `edit`, `mutate` and `lend` is sealed (`'r sealed` in `TYPES`; `edit`'s in `ty_range`). A pending forward declaration forbids running code in its scope (`ty_runs`), since that code may call it. A literal's code is checked as a body that starts on an empty stack (`ty_body` with `lit`), so the names it binds are its own; it runs where it is written, so it runs in the scopes around it too (`ty_runs_floor`).
- **Records** are rows of fields, each a key and its value's type (`K_REXT`); a closed row (`K_RNIL`) has no other key. A record has the keys its literal names: `into` takes `{'k 'p | 'r}` and leaves `{'k 't | 'r}`, so it replaces a value, may change its type, and never adds a key; `at` and `edit` need `'k` too. `at`, `into` and `edit` read the symbol written right before them (forms in `ty_range`, not `TYPES` entries). Every symbol has the one type `K_SYM`; a symbol literal's name sits on its stack cell (`K_SCONS`) for `{...}` keys and `on`'s event. Cells with different names that meet clear it, unless a `{...}` literal has read one as a key: that cell refuses any other (`Ty.rigid`), so an `if`, a `case` or a list cannot join the body that left it with one that leaves another symbol. A word that takes a symbol leaves its cell's name alone (`ty_meet`), and a symbol that passes through `let` or a primitive has none. `at`, `into` and `edit` never fail at runtime, and the runtime does not look for a missing key or a short list. `edit` moves the part out while its body runs and writes it in place.
- **Evaluator**: `build_tuple` turns tokens into a tuple body; `eval_body` runs it. A body never changes once built, so `build_tuple` records its element starts once (`body_starts`) and the header's `flags` carry the index from bit 8 up; `eval_run` reads them there. A word resolves at build time to its primitive (`prim_fns`, indexed by symbol) or, for `X must`, to the fused variant (`prim_must_fns`). A prelude word whose body binds no name, holds no string, list or record literal, and calls only primitives and such words, is copied in place of its call (`inline_ok`, `inline_emit`), with the call's location; a copy that would end in a body is refused, since `let` then reads it as a word. Only a body that no program sees as a value inlines (`build_tuple`'s `run`): the top level, a word's body, literal code and the in-place forms below, each inside only such bodies; `eval` builds `{clauses} case` code with `run` 2, since `ty_case` allows only `'tag (body)` pairs there. A pushed body keeps its words, so `(inc) (1 plus) eq` is 0. The `run` rules name, as tokens, the primitives that run a body and drop it (`dip`, `pthen`, `if`, `while`, `case`). Other words look up a frame binding when they run: a binding is a word (`Binding.word`) when a body was written right before its `'name let`, and a lookup runs a word and pushes any other value. Under `--profile` primitives stay unresolved and nothing is inlined, so every word reaches `prof_dispatch`, except a fused `X must`, which runs directly and is charged to its caller. A `[...]` or `{...}` literal is a tuple flagged `VF_LIST` or `VF_REC`: each time `eval_run` reaches it, `lit_run` runs its code in the running frame and wraps what it left in a list or record header. `{...}` is always a record; only `{clauses} case` is built once, when the program is read. `{clauses} case`, `{(test) (branch) ...} if`, `(body) pthen`, `(body) dip`, `(then) (else) if` and `(pred) (body) while` written in place run from the body itself instead of copying their bodies to the stack and the aux stack; `.githooks/pre-push` times a 600 KB feed, which depends on it. These run in the running frame, never in the frame a body's header names: that is the frame it was built in. `dup`, `over` or a value's name right before `'k at` reads that part alone, with no copy of the whole (`VF_AT`).
- **Lists** are one `Value` that points to a block (`Pack`) of bytes, ints, floats or `Value`s, and each block has one owner. A block of `Value`s holds its elements end to end; `width` is their size when all have the same, so `get` finds one directly, and it is 0 when tagged elements differ in size, so finding one walks from the end. A string literal in a body is a `VAL_LIT`, whose block the program owns: running it pushes a copy. Copies, frees and comparisons of nested values recurse in C, and `c_stack_check` ends one nested too deep with an error.
- **Frames** are lexical. Each run of a body that binds names (`VF_BINDS` on its tuple header, set by `build_tuple`) gets a frame from a pool whose parent is the frame the body was made in; top-level code binds straight into the global frame. A frame counts what keeps it (`refs`): its run, the tuples that close over it (`deep_copy_values`/`deep_free_values` count them, and a lookup's copy counts again) and its child frames. Tuples in its own bindings do not count, so a word's local words do not keep it. At zero it waits on a list, and one loop releases the bindings of every waiting frame, so a chain of closures frees without C recursion. Then the frame goes back to the pool. A run's frame that only the run holds (refs 1, no hash table) skips the waiting list: `frame_end_run` releases its bindings and pools it. A primitive's `POP_BODY` bodies, and `case`'s clause list, lose their reference when it returns (`staged`). `case` clauses run in the frame that runs `case`. Refcounts free no cycle, so the checker forbids the binding that would close one (`ty_taint`, `ty_no_body`, `P_NOFN`): once a body that makes a frame has pushed a body as a value (not an in-place if, while, dip, pthen or case body), a `let` in it may not bind a value that holds a body. A body bound before that point, or as a word, is fine; a generic word's variable bound there takes `P_NOFN`, so a caller that passes a body is refused. The top level's frame is never freed and is exempt. Each binding owns a heap block of its values. The hot lookup and bind paths are forced inline.

### The pile prototype

`prototype/pile.c` is a trial of the next design, apart from `slap.c`. Run a program with `make prototype/pile && prototype/pile < prototype/dict.slap`.

- `--check` checks the types and runs nothing. It takes a window's words on any build.
- `--show` prints the loops that keep what each turn makes, and the bytes each stack held.
- `--profile` prints one `word;word;word nanoseconds` line for each call path at exit, for [FlameGraph](https://github.com/brendangregg/FlameGraph). It counts processor time, not waiting. A primitive is a place on the path, and so is a name that copies more than two words. Recursion folds into one place.
- An error names the line, says what was expected and what arrived, quotes the line and marks the word that failed. A word of the prelude fails at its call in your program:

  ```
  -- line 1: there is no element 5 in a list of 2

      [1 2] list 5 nth print
                   ^^^
  ```
- With a terminal on stdin it is a shell: it prints the stack after each line, and a line that fails leaves everything as it was. `^C` stops the line that runs. What a line leaves has the type it has at the end of that line, so `none` on its own line is a tag with no other alternative.
- `make pile-wasm FILE="prototype/snake.slap"` writes a program as a web page. There a stack takes 64 MB instead of 512, and the socket words are refused.

```
pile (0 (dup 5 lt) ('i let i i mul push i 1 plus) while drop) build print      -- [0 1 4 9 16]
{'odd pile 'even pile} ([1 2 3] ('x let x 2 mod ((x push) 'odd edit) ((x push) 'even edit) if) each) build print
stack (1 push 2 push pop must print) build print                               -- 2, then [1]
[7 8 9] 5 1 set print print                                                    -- {} 'ok, then [7 5 9]
pile (7 push 0 ref must 'r let 8 push 9 r store) build print                   -- [9 8]
```

| | `pile` | `stack` | `4 slots`, `[1 2 3]` | list, `"text"` |
|---|---|---|---|---|
| Written in a type | `int pile` | `int stack` | `int 4 slots` | `int list`, `str` |
| Lies | on a stack of its own | on a stack of its own | inside the value | on a stack, or in the program |
| A name, `dup`, a literal | refused: it has one owner | refused | copies it | shares its address |
| `push` | yes | yes | yes; past the last slot the program stops | no |
| `pop` | no | yes | yes | no |
| `set` | yes | yes | yes | no |
| `len`, `get` | yes | yes | yes | yes |
| `each` | of its `view` | after `build` | yes | yes |
| `slice` | of its `view` | after `build` | after `list` | yes |
| `ref` | yes | no | no | yes, to `load` only |

- `START (body) build` turns each pile and stack in START into a list. There is no heap, and a push never moves what is there. `[1 2] list` copies slots into a list.
- `NOTE:` A pile never shrinks, and a stack does. Alternative: one growing kind, with `pop` allowed while no ref is used later. It takes a liveness check through every loop and word.
- `NOTE:` A list never changes. Alternative: change it in place. It needs a borrow checker, since names share it. So a pile that `view` reads is never changed by `set` or `store`, and only grows.
- `NOTE:` Slots say how many in their type, so `4 slots` takes a written number. Alternative: a length known only at run time. The value's size would then be unknown when the stack is planned.
- `i ref` gives a ref to an element: one word, an address. `load` copies the element out and `value ref store` overwrites it. `value add` pushes a value and gives the ref to it. `eq` compares two refs, into any piles.
- A ref's type holds the pile it points into, though it is not written: `node ref`. In an effect, a ref points into the pile there whose elements have its type. When the effect has no such pile, or the word reads the ref by a name from outside it, the word can load from the ref and not store. A ref into one pile never stands for a ref into another, and after `build` a ref only loads.
- `NOTE:` A ref into a list and a ref into an open pile may meet in one value, as in `test (r) (old) if`. Then nothing may `store` through a ref into that pile. Alternative: refuse the meeting. A loop could then not collect a ref while its pile is open.
- `NOTE:` The checker walks a loop's body twice, the second time with new piles and new names. So what one turn keeps is checked as what the next turn finds: a ref into a finished list, or a body whose names have new values, as in `none [1 2 3] ('i let drop (i print) ok) each`, which is refused. Alternative: one walk, and a rule for each kind of thing that a turn can keep. A rule that is forgotten is a hole.
- `'point [{'x int 'y int}] type` names a type for later effects. A type may contain itself behind `ref` or `list`: `prototype/tree.slap` is a search tree with refs, and `'tree [{'leaf int 'branch tree list} either] type` one with lists. The refs in such a type all point into one pile. It can't have a type variable.
- `{'pile (push) 'array (...)} ['a 't kind 'a] ['a 't kind] generic 'put let` makes one word for many containers. `'t` is the value's tag, or `'pile`, `'stack`, `'slots` or `'list`. The clause is picked when the program is planned, and a value that has only one possible tag does not store it.
- `NOTE:` A body releases what it made, unless it hands back a list, a ref or a body, or stores one into a pile from outside. Alternative: lifetimes on each list type. They release sooner, but each signature carries them. The cost here is a loop that touches a pile of lists each turn: it keeps its scratch until the build ends. Read a finished dict by name, not from the stack, and the loop releases again.
- `NOTE:` Words are written out at each call with concrete types, and a word that calls itself is compiled once for each set of types. Alternative: tags at runtime, as in `slap.c`. They cost a header on each value. The cost here: which body runs must be known before the start, so an `if` cannot choose between two bodies. A program that grows past a million words, or eight million types, is refused.
- A word that calls itself needs `'name [takes] [gives] effect` first. It cannot take a body, make a pile and hand it back, or call itself inside an open `build`.
- A body runs on the stack of the word that takes it, so under its arguments it finds what that word keeps there. `pile (9 push [3 1 2] list ('b let 'a let a push a b lt) sort print) build print` prints `[1 2 3]`, then `[9]`: the pushes went to a pile of `sort`, which drops them. `NOTE:` Alternative: hide what lies under a body's arguments, unless the word says otherwise. A fold is an `each` whose body takes the value under the list, and a word that opens a pile for a body to push to is as common, so most words that take a body would need to say it.
- `div` and `mod` are Euclidean: `-7 2 div` is -4 and `-7 2 mod` is 1.
- `print` shows a text as text when each byte is printable ASCII, and as a list of numbers otherwise, so a stranger's text can't forge a line of a log. `out` writes the bytes as they are, and `say` adds a newline.
- `byte` is a type of its own, packed in a list, a pile or a stack, and `str` is a list of them. `itob` and `btoi` convert. Every other value is 8-byte words.
- `float-bits` gives a float's 64 bits as an int, and `bits-float` the float of such bits. `prototype/lua.slap` rounds to float32 with them.
- `float-str` gives the shortest text of 15 to 17 digits that reads back as the same float, always with a point, as `print` does. `str-float` reads a decimal number exactly, and gives `'no` for any other text and for a number outside a float's range. `NOTE:` Both are C's. Alternative: slap over `fexp` and `flog`. It is off in the last digits.
- `fsqrt`, `fexp`, `flog` and `fatan2` are C's. `ffloor` and `fround` are slap, and give what C's `floor` and `round` give, down to the sign of a 0.
- `NOTE:` An `edit` leaves its record in place when its body uses only the field, and `xs (push) each` is one block copy. Alternative: move the record each time. The state of a large program is one record, so each read of a field then costs the whole record.
- `'x of` puts a copy of the field `'x` on top of the record, short for `(dup) 'x edit swap`.

The words that find, cut and sort are written in slap, over any list, so a text is no special case:

```
"key: value" ": " find print                                                   -- 3 'ok
"a,b,,c" "," split print                                                       -- ["a" "b" "" "c"]
[1 2 3] list 5 take-n print                                                    -- [1 2 3]
["bb" "a"] list ('b let 'a let a len nip b len nip lt) sort print              -- ["a" "bb"]
```

- `take-n`, `drop-n` and `split` give slices, so they copy no element. `take-n` takes as many as there are.
- `find` gives an optional, so a program that forgets the missing case does not compile. `has`, `starts-with` and `ends-with` give 1 or 0.
- `i nth` stops the program when there is no element `i`, and `i get` gives an optional. `v i put` and `v i set` are the same pair for writing.
- `sort` takes the order as a body, and equal elements keep their places. `each` with a value under the list is a fold.
- `(inc) update` changes each element of a pile, a stack or slots in place, and `empty` pops all of a stack. `2 5 copy-out` copies elements 2 to 4 of an open pile or stack into a list, for one that goes on changing.
- `-7 2 quot` is -3, C's division, where `div` gives -4. `x lo hi clamp`, `abs` and `sign` are words of the prelude too.
- `2026 9 23 calendar` gives a day at midnight as the record that `datetime` gives, with its weekday. Months count from 0. A day past the end of its month is one of the next. The years 1900 to 9999 work.
- `seed 6 random` gives the next seed and a number from 0 to 5. `NOTE:` The seed is a value that the program keeps, `(6 random swap) 'seed edit`, and starts from `millis`. Alternative: a primitive that hides it. A run could then not be repeated in a test. It is no source of secrets.
- `prototype/utils` ports `cat`, `wc`, `head`, `grep`, `uniq` and `sort`: `cat prototype/strings.slap prototype/utils/sort.slap | prototype/pile words.txt`. They pass the same checks, `tests/run_utils.py`.
- `NOTE:` A dict is a file of slap over piles, `prototype/dict.slap`, and no word of the language. The key/value server and Lua each hold their own, since one deletes and one keeps an order. Alternative: one dict in the prelude. It would carry both, and every program would compile it.

A window is a stream of events. Build it with `make prototype/pile-sdl`, or pass `--headless` to any build to run without one:

```
{'x 0} ({'keydown (drop (1 plus) 'x edit) 'tick (drop 0 clear (dup) 'x edit swap 50 3 pixel) '_ ()} case) events
```

- `event` gives the next event as `'ok`, or `'no` once the window is closed, as `pop` does at the end of a stack. The events are `tick`, `keydown`, `keyup`, `text`, `mousedown`, `mouseup`, `mousemove` (`{'x int 'y int}`) and `resize` (`{'w int 'h int}`), which comes first. `(body) events` runs the body on each. The program's state stays in place below the event.
- `NOTE:` With no event waiting, `event` shows the canvas, waits for the next frame and gives `tick`. Alternative: `on` and `show`, as in `slap.c`. They take over the loop, and the render body then gets a copy of the state and can't change it.
- `x y w h colour fill-rect` is the one word that draws. `pixel` and `clear` are words over it.
- `rate pcm play` puts 16-bit little-endian stereo after what the speakers still have, and an empty text stops them. `queued` gives the bytes that they have not taken yet: `44100 chunk play queued 0 eq`. Headless, nothing sounds and `queued` is 0.
- A program with a window is one file: its words, then `(... case) 'react let`, then the state and `(react) events`. The larger old ones are two, since the terminal build refuses a drawing word. Here `--headless` runs any of them. `prototype/test.py` runs each without a window, sends it keys, clicks and sizes, and compares a hash of all it drew.
- `gradient`, `ant`, `life`, `dots`, `snake`, `fish`, `flock`, `maze`, `raycast`, `chip8` and `zoom` run alone: `prototype/pile-sdl < prototype/snake.slap`. `fonts`, `scratch` and `clock-app` need `prototype/ui.slap` before them, which measures, wraps and draws text in the fonts of `fonts/`.
- `cal-app`, `book-app`, `audio-app`, `midi-app` and `feed-app` keep a file, through `prototype/state.slap`: `cat prototype/{nodes,json,cbor,state,ui,book-app}.slap | prototype/pile-sdl state.cbor book.txt`. They write the same bytes as the old ones. An app that can't read its file stops, since the next save would write over it. The calendar, the reader and the feed reader read the file again at each save and make their one change to that, so two windows on one file keep each other's entries.
- `NOTE:` An app's state holds no list, so its loop releases what each turn makes. The calendar's events lie in a `stack`, each with the place of its text in a `byte pile`. Alternative: each event with its own `str`. The loop would then keep the scratch of every frame.
- `NOTE:` `feed-app` wraps the open item's text again at each key and each redraw, since its state holds no list. Alternative: keep the lines in slots or a pile, as numbers into the text. It saves a wrap of 4 KiB, and costs a second layout to keep right when the window changes.
- `NOTE:` `audio-app` gives each track a call of `session`, with an event loop of its own, so the track's file goes when the call ends. Alternative: one loop, with the file in its state. It would keep every track that it has played.
- Each draws the same pixels as the old one, with three exceptions. The raycaster's exact distances move the edge of a wall by a pixel now and then. Zoom's powers come from `fexp` and `flog`, which can move the edge of a shade. And the flock follows a mouse dragged out of the window along the window's edge, no longer out of sight.

A socket is a value with one owner, as a pile is. A name, `dup`, `drop` or a container refuses it, and a program that could end with one open is refused too:

```
4321 tcp-listen must tcp-accept must "hi\n" tcp-send must drop tcp-close tcp-close
1 tcp-listen {'ok () 'no (drop)} case        -- refused: one branch leaves a listener, the other nothing
```

- `tcp-listen` gives a `listener`, and `tcp-connect`, `tls-connect` and `tcp-accept` a `socket`, so `tcp-recv` on a listener does not compile. `tcp-close` ends either. The words that take a socket leave it on the stack, under their answer.
- `fail` may leave a socket open, since the program ends there.

`prototype/kv-server.slap` and `kv-client.slap` port the key/value server and its client: `prototype/pile 4321 kv.snap < prototype/kv-server.slap`. They pass the same checks, `tests/run_kv.py`. What they show about the design:

- A pile never shrinks, so a program that runs for months keeps what changes in a `stack`. The store's text lies in one `byte stack`, and the store packs it once most of it is dead.
- Each client's lines and replies are lists of one call of `client`, which ends with an `int`. So the word releases them, and the server's memory stays flat.
- A record prints and lies with its fields sorted by name, however the program writes them.

`prototype/http.slap` ports the HTTP library, `serve.slap` the file server and `fetch.slap` the client: `cat prototype/http.slap prototype/serve.slap | prototype/pile 8080 .`, then `cat prototype/http.slap prototype/fetch.slap | prototype/pile example.com 443 / -s`. They pass the same checks, `tests/run_serve.py`. What they show about the design:

- `tcp-connect` and `tls-connect` have one type, so `"-s" given (tls-connect) (tcp-connect) if` picks one, and the rest of the client does not know which.
- A slice shares its text. So `parse-http` cuts the status, each header and the body out of the reply without a copy.
- `https-get` puts the reason for a failed read behind the bytes of the reply, and an int says where it starts. A text in the loop's state would be a list in it, and the loop would then keep every chunk twice.
- `recv-until` starts no new read once a client has had 30 s. The last read may take 30 s more, so a slow client holds the server for a minute at most. The old server waited as long as a byte came now and then.
- A reply's header and body go out in two sends. One text of both would copy the file, and a large file and its copy do not fit on one stack.
- `read` gives `'no` for a file of more than 256 MiB, with "File too large", so the server answers 500 and goes on.
- `http.slap` also holds what its two servers share: `recv-until`, `parse-request`, `respond`, `accept-loop`, `url-decode` and `escape`. `accept-loop` and `recv-until` take a body, so each server has its own client and its own rule for a whole request.
- `why path is-missing`, a word of the prelude, tells a path that names no file from one that can't be read.

`prototype/wiki.slap` ports the wiki: `cat prototype/http.slap prototype/wiki.slap | prototype/pile 8080 examples/wiki-pages`. It passes the same checks, `tests/run_wiki.py`. `request-in` reads the bytes so far as `'ok`, `'no` or `'part`, so one word says whether to read on, to answer or to refuse. The old one asked three words, and each looked for the headers again. A header line without a colon now gets a 400, and so does a form with a second field. A page file over 1 MiB gets a 500, since a page grows as it turns into HTML.

`prototype/flac.slap` ports the FLAC decoder. With `flac-run.slap` after it, `prototype/pile song.flac` writes the audio to stdout, the same bytes as before, and with no file it tests itself. What it shows about the design:

- A decoder's state is a plain record of numbers, and the file goes beside it: `file decoder flac-next`. With the file in the record, a player's loop would carry a list from turn to turn, so it could release nothing and would keep all the audio that it has played. `--show` names such a loop.
- `flac-open` pads and copies nothing: a read past the end of the file gives 0.
- A prediction reads the samples before it from the pile that it adds to: `len ... j get must`. The old one kept its output on the stack too, but with 32 zeros in front, and wrote out the sum over the taps by hand for speed. Here a loop over the taps is fast enough.
- `flac-frame` pushes its audio on the chunk's pile, and all that it made on the way is released at its end. So a decoder holds the file, the chunk and one frame.
- `flac-decode` gives at most 256 MiB, half of what one stack holds. A loop over `flac-next` has no such limit.

`prototype/mp3.slap` ports the MP3 decoder, and `mp3-run.slap` runs it as `flac-run.slap` does the other: `prototype/pile song.mp3`. A damaged file gives the same bytes or the same refusal as before. What it shows about the design:

- A frame needs numbers from the frame before it: the overlap, the filter's rows and the bit reservoir. They lie in slots inside the decoder's record, `{'over float 288 slots 'rows float 480 slots 'spots int 39 slots}`. So a player's loop carries no list, and its memory stays flat.
- Each stage of a granule takes a list and builds the next one, and a frame's slots are built anew from the last. Only `antialias` writes over samples, in the pile that it has just made, and `intensity` sets a few numbers in slots.
- The reason that a stream ends early is a tag with its numbers, `'fault`, and the text is made when `mp3-decode` or `mp3-next` gives it. A text in the state would be a list in the state.
- It needs no `fpow`: `fsqrt` gives the powers of two by quarter steps, and Newton's steps give `x^(4/3)`.
- `mp3-decode` gives at most 256 MiB, as `flac-decode` does. The old one gave up to 1 GiB.

`prototype/wav.slap` ports the WAV decoder, and `wav-run.slap` runs it. A program can hold all three decoders and `http.slap`: `NOTE:` where two libraries used one name, it starts with the library's own, as `flac-byte` does. Alternative: a prefix on each name. It costs every line of a library, for clashes that a test finds. A sample's width and format are known before the first frame, so `each-frame` takes the body that reads one sample, and each of the four kinds gets a loop of its own with no test inside. `wav-decode` gives at most 256 MiB. A loop over `wav-next` has no such limit.

`prototype/midi.slap` ports the MIDI library, and `render-midi` plays its events through SoundFonts into 44.1 kHz stereo. `cat prototype/midi.slap prototype/midi-run.slap | prototype/pile` tests both. The last argument is the font of each channel from 0 up, and `""` is no font:

```
"song.mid" read must midi-decode must ["piano.sf2" "bass.sf2"] list render-midi {'ok (out) 'no (say)} case
```

- It gives the same samples and the same refusals as `slap.c`, but for the length. The audio lies on one stack, so a song may last about 50 minutes, where the old one stopped at 101.
- An event is a record, `{'tick 'status 'channel 'a 'b}`. The old one packed each into 10 bytes, and `midi-events` made them. `midi-decode` is a pass over what `midi-tracks` gives, so one reader does both.
- `NOTE:` A meta event may have any type up to 255, as real files do, and `midi-encode` writes each that `midi-tracks` reads. Alternative: refuse a type past 127, as the standard says. A file that any player opens would then not open.

`prototype/formats.slap` holds the seven small formats of `examples/lib` in one file: `icn`, `chr`, `nmt`, `gly`, `ufx`, `tga` and `ulz`. `NOTE:` A pixel is a byte, so an image is a `str`. Alternative: an int each, as in the old libraries. It takes eight times the memory, and saves a `btoi` where a program adds pixels up. `prototype/banner.slap` and `prototype/plasma.slap` run on it and pass the same checks, `tests/run_codec.py`: `cat prototype/strings.slap prototype/formats.slap prototype/banner.slap | prototype/pile "Hi!"`.

`prototype/json.slap` ports the JSON library, and `prototype/todo.slap` runs on it, with the same checks, `tests/run_todo.py`. A decoder is a body, as before:

```
"{\"a\": [1, 2, 3]}" "a" jd-int (1 plus) d-map jd-list jd-field jd-run print     -- [2 3 4] 'ok
"{\"a\": [1, true]}" "a" jd-int jd-list jd-field jd-run print                       -- "$.a[1]: expected int, got bool" 'no
```

- A JSON value is a list of nodes in reading order, each with the number of nodes that it spans. So a part of a document is a slice, and a decoder copies nothing. `NOTE:` Alternative: a type that contains itself behind `list`. A part is then as cheap, but the reader needs an open pile for each level of nesting.
- A decoder that takes decoders is a word that takes bodies and gives one. The checker resolves them all before the program runs, so nothing is made at run time. It also means that no `if` can pick a decoder: `d-and-then` takes a check that gives `'ok` or `'no`, `d-or` takes two decoders where `jd-one-of` took a list, and `jd-maybe` is a field that may be missing.
- A decoder that is built and then named works in one place only, since its types are settled there: write `("a" jd-int jd-field) 'a-of let`, a body that builds it at each use.
- An int may have all 64 bits, and a number past them is refused. The old library stopped at 18 digits.
- `je-int`, `je-str`, `je-list`, `je-obj` and the others make JSON values, the same as those that are read, and `json-render` writes one.

`prototype/cbor.slap` reads and writes CBOR as the same kind of value, with `'bytes` as one kind more. All decoders and makers of `json.slap` work on it, so it holds only a reader, a writer and two words for bytes: `cat prototype/nodes.slap prototype/json.slap prototype/cbor.slap prototype/cbor-run.slap | prototype/pile` runs the RFC's own examples. The old library had a second copy of each decoder.

`prototype/nodes.slap` holds what JSON, CBOR and XML share, and each of them needs it before it: the list of nodes, the reader that stops with a reason and a byte offset, the search for a key that comes twice, and the decoders `d-map`, `d-and-then`, `d-or` and `d-succeed`.

`prototype/xml.slap` ports the XML library, and `prototype/rss.slap` the feeds on it. `prototype/feed.slap` prints a feed and passes the same checks, `tests/run_feed.py`: `cat prototype/{nodes,xml,rss,feed}.slap | prototype/pile examples/feeds/sample.xml`.

- An element's nodes are its attributes, then its texts and elements. `xe-elem` takes a name, a list of `{'name 'value}` attributes and a list of children, and `xml-render` writes them.
- A child or an attribute that may be missing has a decoder of its own, `xd-maybe-child` and `xd-maybe-attr`. The old library tried any decoder and read its message to see whether something was only missing.
- A line end or a tab in an attribute's value is read as a blank, as the XML standard says. The old library kept it, and now reads a blank too.

`prototype/uxn.slap` ports the machine of `examples/uxn.slap`. With `uxn-run.slap` after it, `prototype/pile game.rom 60` prints the same palette and pixels, and with `uxn-sdl.slap` it runs in a window. Its machine is one record, `{'mem byte pile 'px byte pile 'pc int ...}`. What it shows about the design:

- An opcode is a number from the ROM, and `case` takes tags. So a list of 32 tags turns the number into one, `OPS op get must nip {'add (...) 'sub (...)} case`, and the 32 bodies become a jump table.
- A word may take a body and run it inside a pile that it opens: `('ok? let 'rom let rom boot (256 20000 run-at ok? apply) build drop) 'try let` tests one ROM on a machine of its own.
- A new machine is five block copies from a list of zeros, so each test makes one instead of clearing the last.
- The window's shell holds the machine in its own record, and draws straight from it. The old shell got a copy to draw from, so it handed the changed part of the screen from one body to the other.

`prototype/lua.slap` ports `examples/lua.slap`, with its pico8 and tic80 screens. `cat prototype/lua.slap prototype/lua-run.slap | prototype/pile prog.lua` runs a program, and with `cart.p8 60` it runs 60 frames of a cart and prints the screen. `cat prototype/lua.slap prototype/lua-sdl.slap | prototype/pile-sdl cart.p8` plays a pico8 cart in a window. It passes the same checks, `tests/run_lua.py`. Its state is one record of piles and stacks, and a Lua table is an index into three of the piles. What it shows about the design:

- Each phase finishes its lists, and every later word reads them by name. Nothing threads the source, the tokens or the code through the stack.
- A Lua value and an instruction are tagged types, so `case` runs each instruction and the checker sees that a handler fits its operand.
- A value above the state hides it, so a word names what it read before it reads more: `kind 'k let kind2 'k2 let k k2 eq`.
- A word with an effect can read only names bound before the effect line, so its constants stand above it.
- A string's text lies in a pile that only grows, so reading it is a `view` and a `slice`, with no copy. A join is `cat`, and a new text goes to the pile as one block copy, only if it is not there already.
- The screen is a `byte pile` in the machine's record. The sprite sheet, the map, the flags and the palettes share a second one at fixed places, since each open pile takes one of the interpreter's stacks.
- Each builtin is a record of its name and a tag, in one list. The name goes to the compiler and to the error message, and `case` on the tag runs the builtin.
- Each shape, such as a circle or a text, is a word with an effect line, so it is compiled once and what it made is gone when it returns. A cart's memory therefore grows only with the strings, tables and closures that it makes.
- pico8's tables for sine, arctangent and the font are texts of hex digits, read a value at a time, so nothing is decoded at the start.

### Fallible operations

These return `value ok` on success and `none` (or `payload no`) on failure:

| Operation | Success | Failure |
|---|---|---|
| `pop` | list, then `element ok` | list, then `none` when empty |
| `get` | `element ok` | `none` out of bounds; the list stays under the result either way |
| `put` | `list ok` | `none` out of bounds |
| `index-of` / `str-find` | `index ok` | `none` |
| `utf8-check` | `1 ok` | `offset no`: the byte offset of the first invalid sequence |
| `of` (dict lookup) | `value ok` | `key no` |
| `read` / `write` / `ls` | `bytes ok` / `1 ok` / `entries ok` | `"path: reason" no`, the reason from `strerror` |
| `render-midi` | `{'rate 'pcm} ok` | `message no`: a missing preset, font or channel, no notes, only silence, or past 1 GiB; a malformed event list dies |
| `midi-decode` (midi.slap) | `{'division 'events} ok` | `"midi: ... at byte N" no` |
| `flac-decode` (flac.slap) / `mp3-decode` (mp3.slap) | `{'rate 'pcm} ok` | `"flac: ..." no` / `"mp3: ..." no` |
| `wav-decode` (wav.slap) | `{'rate 'pcm} ok` | `"wav: ..." no`: a format it does not read, a bad chunk, or no audio |
| `tcp-connect` / `tls-connect` / `tcp-send` / `tcp-recv` / `tcp-listen` / `tcp-accept` | `socket ok` / `socket ok` / `1 ok` / `data ok` / `socket ok` / `client ok` | `message no` |

A connected socket times out: `tcp-recv` after 30 s with no data (`SO_RCVTIMEO`, set in `sock_setup`, so never on a listening socket), and over TLS 30 s after it starts, since a record that drips in would restart that timeout with each byte; `tcp-send` 30 s after it starts (it sends without blocking and polls, since a blocking send restarts its timeout on any progress); `tcp-connect` after 10 s, and `tls-connect` when the connect and the handshake together pass 10 s. A TLS socket keeps its `SSL*` in `tls_of[fd]`; `tcp-send`, `tcp-recv` and `tcp-close` (`sock_close`) branch on it, and every OpenSSL call ignores SIGPIPE while it runs (`tls_enter`), since OpenSSL sends with write(2). `tcp-accept` blocks, and skips a client that resets before it is done (a failed accept, or on macOS a refused socket option); `tcp-listen` binds loopback. `write` replaces a regular file atomically (`write_atomic`: a `.slapXXXXXX` temp in its directory, fsync, rename; mode and group kept, a symlink followed, a file the user may not write refused). Where a replacement could not match the file (another owner, a hard link, a directory the user may not write, a refused fchmod or fchown) and for a device, FIFO or directory, it writes in place (`write_in_place`). slap ignores SIGXFSZ, so a size limit fails the write. A SIGKILL between mkstemp and rename leaves the temp. `read`, `write`, `ls`, `tcp-connect` and `tls-connect` give `'no` for a path or host with a NUL byte (`"path: contains a NUL byte"`). `at` and `edit` are not fallible: the checker proves the key, and `at must` is an error unless the field holds a result. `take-n`/`drop-n` clamp a count past the end; a negative count is an error. `must` unwraps `'ok` and dies on anything else. Bodies given to `each`, `filter`, `fold`, `edit`, `mutate` and `lend` must leave exactly one value; the checker proves it.

## TODO

- TODO: You run every program of this repo on `prototype/pile.c`, and `slap.c` is gone.
  1. Point `tests/run_uxn_refs.py` at the port, move `tests/errors.slap` and `tests/expect.slap`, and the audio app's real-time run in `push()` of `tests/suite.py`. Then delete `slap.c` and rename `prototype/pile.c`.
