![FontBook](assets/fonts.png)

<p align="center">
  <img src="assets/life.gif" width="240" alt="Game of Life">
  <img src="assets/flock.gif" width="240" alt="Boids flocking">
  <img src="assets/ant.gif" width="240" alt="Langton's ant">
</p>

# slap

A stack language with static types and memory that you can see. There is no garbage collector and no hidden copy: each value has one place, and the checker proves before a program starts that nothing points at memory that is gone. One C file.

## install

```bash
brew install surprisetalk/tap/slap
```

The examples need the repo. It also builds from source:

```bash
git clone https://github.com/surprisetalk/slap && cd slap
make slap                            # needs OpenSSL
```

## quick start

```bash
echo "'terminal platform 2 3 add print" | ./slap      # 5
./slap < examples/euler/1.slap      # 233168
```

With a terminal on stdin, `slap` is a shell. It prints the stack after each line, and a line that fails leaves everything as it was. `^C` stops the line that runs.

```
$ ./slap
> 1 2 add
3
> dup 'x let
3
> x 0 div
-- line 3: div: 3 by 0

    x 0 div
        ^^^
3
```

To print in the shell, say `'terminal platform` once.

What a line leaves has its last type at the line's end. An empty `pile` holds `{}` from then on, so push to it on the line that makes it.

A file whose first line is `#!/usr/bin/env -S slap --run` runs by its name, once `chmod +x` has made it a program.

For windows, sound and the mouse:

```bash
make slap-sdl                        # needs SDL2
./slap-sdl < examples/life.slap
```

```
slap [--check] [--headless] [--profile] [--show] [args...] < file.slap
  --check      check the types and run nothing. It takes a window's words on any build
  --headless   run a program with a window without one: no keys, and frames as fast as they come
  --profile    at exit, print one `word;word;word nanoseconds` line for each call path to stderr
  --show       print what the program imports, which platforms it and they are given, the loops that
               keep what each turn makes, and the bytes that each stack held
  --run FILE   the last flag: runs FILE, and leaves stdin to the program, as in slap --run prog.slap a b < data.txt
```

## language tour

In each sample, what follows `-->` is what that line prints. `make test` runs them all.

Printing is not built in: it comes from a platform, which the first line of a file asks for. The samples here leave out `'terminal platform`, and name any other.

### the stack

A program is a row of words, read from left to right. A number or a text goes on the stack, and a word takes its input from there and leaves its answer.

```slap
2 3 add print                    --> 5
10 3 sub print                   --> 7
"hello" print                    --> hello
1 2 swap print print             --> 1
                                 --> 2
```

`--` starts a comment. The rest of the punctuation is `[]`, `{}`, `()`, `'` and `"`, and three marks that only shorten: `=x` is `'x let`, `.x` is `'x at` and `#x` is `'x tag`.

### names

`'x let` takes the top of the stack and gives it a name, and `=x` is short for it. A name is never given twice where it can be seen, and it lasts to the end of the brackets around it.

```slap
3 'width let 4 'height let
width height mul print           --> 12
5 =depth depth print             --> 5
```

### bodies and words

Code in `(...)` is a body. It does not run until something runs it, and a body with a name is a word.

```slap
(dup mul) 'square let
7 square print                   --> 49
5 (1 add) apply print            --> 6
1 2 (10 add) dip print print     --> 2
                                 --> 11
```

`dip` runs a body under the top value. A word may take bodies, and names what it takes from the top down:

```slap
('f let 'x let x f apply f apply) 'twice let
3 (2 mul) twice print            --> 12
```

`def` is `let` with the name first, so a long word says what it is called before it says what it does. A body right there becomes a word, with its effect or without, and anything else a value:

```slap
'square (dup mul) def
'total [int list] [int]
  (0 swap (add) each) effect def
'width 640 def
7 square print                   --> 49
[1 2 3] list total print         --> 6
width print                      --> 640
```

A word is written out at each call with the types of that call, so one definition works for all types and costs nothing at run time.

### choosing

A test gives a `bool`, `true` or `false`, and `if`, `while` and `assert` take nothing else. An int is not one, so compare it: `n 0 neq`. `b (1) (0) if` makes an int of a bool.

```slap
5 3 lt ("less") ("not less") if print                      --> not less
5 3 lt print                                               --> false
7 'n let
{(n 0 lt) ("negative") (n 0 eq) ("zero") ("positive")} if print      --> positive
```

Both branches must leave the same types. `test (body) when` is an `if` with nothing to do otherwise.

### loops

`while` takes a test and a body. `for` counts: its body finds 0, then 1, and so on.

```slap
0 (dup 3 lt) (inc) while print             --> 3
0 5 (add) for print                        --> 10
1 10 (drop 2 mul) for print                --> 1024
```

`each` runs a body on each element. A value that lies under the list goes from turn to turn, which makes it a fold:

```slap
[1 2 3] (print) each                       --> 1
                                           --> 2
                                           --> 3
[1 2 3] list 0 swap (add) each print       --> 6
```

### records

`{'key value ...}` is a record. `'key at` takes a field out, and `.key` is short for it. `'key of` copies one and leaves the record, `value 'key set` puts a new value there, and `(body) 'key edit` runs a body on one in place. The checker knows each record's keys.

```slap
{'name "Ann" 'age 41} 'ann let
ann 'age at print                          --> 41
ann .age print                             --> 41
ann (1 add) 'age edit print                --> {'age 42 'name "Ann"}
ann 50 'age set print                      --> {'age 50 'name "Ann"}
```

`(body) 'key ask` asks a field something and leaves the record under the answer, so `(count) 'xs ask` is the length of a pile that lies in a record. Values that an `edit` leaves under its result end up under the record.

### tags

`'x tag` marks a value as one of several kinds, and `#x` is short for it. `case` picks a body by the mark. A `case` that forgets one does not compile. `'_` takes the rest. `case` also picks by a number or a text, and then `'_` must be there, last.

```slap
'shape [{'circle float 'rect {'w float 'h float}} either] type
'area [shape] [float]
  ({'circle ('r let r r mul 3.14159 mul) 'rect ('s let s 'w at s 'h at mul)} case) effect def
2.0 'circle tag area print                 --> 12.56636
{'w 2.0 'h 3.0} 'rect tag area print       --> 6.0
"stop" {"go" (1) "stop" (0) '_ (-1)} case print      --> 0
```

A word that can fail gives `'ok` with the answer or `'no` with the reason. `ok` and `no` make them. `then` runs a body that can fail too on an `'ok`, `else` makes an answer of the reason, and `(fail) else` stops the program on a `'no`:

```slap
[10 20 30] 1 get print                     --> 20 'ok
"12" str-float (2.0 mul ok) then print     --> 24.0 'ok
"x" str-float (drop -1.0) else print        --> -1.0
[10 20 30] 5 get print                     --> {'of 3 'place 5} 'no
```

A tag with one kind tells two values of one type apart. A `user` can't go where a `team` should:

```slap
'user [{'user int} either] type
'user-name [user] [str]
  ({'user (int-str "user " swap cat)} case) effect def
7 #user user-name print                    --> user 7
```

### four containers

```slap
[1 2 3] print                                                        --> [1 2 3]
4 slots (1 push 2 push) apply print                                  --> [1 2]
pile (1 push 2 push) build print                                     --> [1 2]
stack (1 push 2 push pop (fail) else print) build print              --> 2
                                                                     --> [1]
```

| | `pile` | `stack` | `4 slots`, `[1 2 3]` | list, `"text"` |
|---|---|---|---|---|
| Its type | `int pile` | `int stack` | `int 4 slots` | `int list`, `str` |
| Lies | on a stack of its own | on a stack of its own | inside the value | on a stack, or in the program |
| A name, `dup`, a literal | refused: it has one owner | refused | copies it | shares its address |
| `push` | yes | yes | yes; past the last slot the program stops | no |
| `pop` | no | yes | yes | no |
| `put` | yes | yes | yes | no |
| `count`, `peek` | yes | yes | yes | yes |
| `len`, `get` | of its `view` | after `build` | yes | yes |
| `each` | of its `view` | after `build` | yes | yes |
| `slice` | of its `view` | after `build` | after `list` | yes |
| `ref` | yes | no | no | yes, to `load` only |

- A **pile** only grows, so what points into it stays good. A **stack** grows and shrinks, so nothing may point into it.
- **Slots** are a value like an int: their size is in their type, and a copy is a copy.
- A **list** never changes, so names share it and `slice` cuts it without a copy. A text is a list of bytes.

`START (body) build` opens each pile and stack in START, runs the body, and turns them into lists. START may be a record of several:

```slap
{'odd pile 'even pile}
([1 2 3 4] ('x let x 2 mod 1 eq ((x push) 'odd edit) ((x push) 'even edit) if) each) build print
--> {'even [2 4] 'odd [1 3]}
[1 2] list 3 4 range cat print             --> [1 2 3]
```

### arithmetic on slots

`add`, `sub` and `mul` take two slots of one size as one value:

```slap
[1.0 2.0 3.0 4.0] [0.5 0.5 0.5 0.5] mul print                        --> [0.5 1.0 1.5 2.0]
```

That is one instruction, however many there are, so 16 floats take little longer than 8. An `if` can't go 16 ways. So compute both sides, and `pick` by what `below` says:

```slap
[1 7 3 9] =a [4 4 4 4] =b
a b below print                                                      --> [true false true false]
a b below a b pick print                                             --> [1 4 3 4]
```

`append` fills slots from a list in one copy, and adds them to a pile. Here are the squares of a list, 4 at a time:

```slap
0 8 range =xs
pile (2 (4 mul =i 4 slots xs i dup 4 add slice append dup mul append) for) build print
--> [0 1 4 9 16 25 36 49]
```

- Both sides hold as many elements, or the program stops.
- A number doesn't mix with slots. Make slots of it once, outside the loop: `16 slots 16 (drop 0.5 push) for =HALF`.
- It pays when each element takes many steps. In a loop that ends at another turn for each element, put a new one in the place of one that is done.

### packs

A `pack` is a pile whose elements take only the room that each needs. In a pile, every `shape` takes the room of the largest, three words. In a pack, the tag is one byte and only its own payload follows, so these three take 27 bytes in place of 72:

```slap
'shape [{'dot {} 'circle float 'rect {'w float 'h float}} either] type
'area [shape] [float]
  ({'dot (drop 0.0) 'circle (=r r r mul 3.0 mul) 'rect (=s s .w s .h mul)} case) effect def
pack ({} #dot push 2.0 #circle push {'w 2.0 'h 3.0} #rect push) build =shapes
shapes print                               --> [{} 'dot 2.0 'circle {'h 3.0 'w 2.0} 'rect]
0.0 shapes (area add) each print           --> 18.0
```

The elements differ in size, so none is found by its place:

```slap
pack (1 push) build 0 1 slice
-- line 1: slice: expected 'a list, got int packed.
   the elements of a pack differ in size, so none is found by its place. each goes over them once build is done, list makes a list of them, and push-ref leaves a ref to the one it pushes

    pack (1 push) build 0 1 slice
                            ^^^^^
```

- `push`, `append` and `count` work on an open pack, whose type is `shape pack`. It has one owner, as a pile has.
- `build` makes a `shape packed` of it, which never changes and is shared by address, as a list is. `each`, `len`, `map`, `filter`, `sum`, `print` and `eq` take it, and `list` copies it into a list.
- `get`, `peek`, `put`, `pop`, `slice`, `view` and `ref` refuse it. For an element out of order, keep the ref that `push-ref` gives.
- It helps when most elements are small and a few are large, or when they hold bytes and bools, and a program only goes over them in order. A text is packed already.

A ref from an element to one before it takes as few bytes as the way back needs: one under 128 bytes, two under 16 KiB. So a tree is built from its leaves up, and here 11 nodes take 39 bytes:

```slap
'expr [{'num float 'add {'l expr ref 'r expr ref}} either] type
'eval [expr ref] [float]
  (load {'num () 'add (=n n .l eval n .r eval add)} case) effect def
'leaf [expr pack float] [expr pack expr ref]
  (#num push-ref) effect def
'doubled [expr pack expr ref int] [expr pack expr ref]
  (=n =r n 0 eq (r) ({'l r 'r r} #add push-ref n dec doubled) if) effect def
pack (1.0 leaf 10 doubled eval print) build drop               --> 1024.0
```

Such a ref only loads: a new value could take more room than the old one, so `store` refuses it.

### what costs memory

| You write | It costs |
|---|---|
| a name, `dup` | a copy of the value itself: one word for an int or a list, all of it for a record or slots |
| `slice`, `take`, `skip`, `split`, `get` of a text | nothing: they share the list |
| `push`, `append` | the elements, at the end. What is there never moves |
| `map`, `filter`, `cat`, `join`, `list`, `sort` | a new list. Each has a `build` inside |

There is no heap. Each open pile and stack has a stack of its own, and memory is given back as the stacks unwind: a body releases what it made when it ends, unless it hands back a list, a ref or a body, or stores one into a pile from outside. `slap --show` names each loop that keeps what its turns make.

### refs

`i ref` gives the address of an element of a pile or a list. `load` copies what is there out, and `value ref store` overwrites it.

```slap
pile (7 push 0 ref (fail) else 'r let 8 push 9 r store) build print           --> [9 8]
```

A ref's type holds the pile it points into, so a ref can't outlive its pile, reach into another one, or change a finished list. A type may contain itself behind a `ref` or a `list`, which makes trees:

```slap
'tree [{'leaf int 'node tree list} either] type
'total [tree] [int]
  ({'leaf () 'node (0 swap (total add) each)} case) effect def
'wrap [tree] [tree]
  () effect def
[1 'leaf tag wrap [2 'leaf tag wrap 3 'leaf tag wrap] list 'node tag wrap] list 'node tag total print       --> 6
```

`examples/tree.slap` is a search tree with refs, and `examples/lib/dict.slap` a hash table.

### effects

`[takes] [gives] (body) effect` says what a body takes and gives, the last of each at the top. The checker proves it, and that it holds for every type that a caller may pick. A `'a` may be a pile, a stack or a body only where the body can take one. It says what the word is for, and an error then stands where the mistake is.

```slap
'area [int int] [int]
  (mul) effect def
3 4 area print                              --> 12
'square [number] [number]
  (dup mul) effect def
1.5 square print                            --> 2.25
'older [{'age int 'r}] [{'age int 'r}]
  ((inc) 'age edit) effect def
{'name "Ann" 'age 41} older print           --> {'age 42 'name "Ann"}
'fold ['a list 'b (['b 'a] ['b])] ['b]
  ('f let swap (f apply) each) effect def
[1 2 3] list 0 (add) fold print             --> 6
```

The types are:

| Type | |
|---|---|
| `int` `float` `byte` `bool` `sym` `str` `socket` `listener` | |
| `number` | an int or a float, and the same one in all of the effect |
| `'a` | any type, and the same one in all of the effect |
| `{'x int 'y int}` | a record. With a name at its end, as in `{'x int 'r}`, it may have more fields |
| `{'ok int 'no str} either` | a value with one of these tags. It too may end in a name |
| `T list` `T pile` `T stack` `T pack` `T packed` `T 4 slots` `T ref` | |
| `T list-or-slots` | either of the two, and so for each such row of the four containers. `T container` is any of them. None of these names takes a pack. The body must take each, and each container that the word takes may be of another kind. So a word that needs two of one kind, as `eq` does, says which: `int list int list`. One in the result, or in a body's effect, is of the kind that the body gives it |
| `(['a] ['b])` | a body |

`'point [{'x int 'y int}] type` gives a type a name. `slap --show` prints the effect of each word that does not call itself, to paste around its body. A word that always stops the program has none, and one that applies a body may show an `'a` first that stands for all that lies below: leave it out. It also names each file that the program imports, and who is given which platform.

A word that says its effect outside of all brackets is compiled once for each set of types, and not written out at each call. So a long word with many calls wants one, and a word that calls itself needs one, since its type can't be found otherwise:

```slap
'fact [int] [int]
  (=n n 1 le (1) (n 1 sub fact n mul) if) effect def
20 fact print                              --> 2432902008176640000
```

Some words are written out all the same: one that takes or gives a body, one that gives a pile that it made, and one that takes `T list-or-slots` or the like. Such a word can't call itself, and no word can call itself inside an open `build`.

For two words that call each other, `'name [takes] [gives] effect` stands before both and says it for the one that comes later:

```slap
'odd? [int] [bool] effect
'even? [int] [bool]
  (=n n 0 eq (true) (n 1 sub odd?) if) effect def
'odd?
  (=n n 0 eq (false) (n 1 sub even?) if) def
10 even? print                             --> true
```

### platforms

`'files platform` gives a file the words that read and write files, and so for each thing outside of a program that it can touch. So the first lines of a file say what it may do, and `slap --check --show < prog.slap` says it of all that a program imports, and runs none of it.

```slap
'files platform
"no-such-file" read (drop "none") else print      --> none
```

```bash
echo '1 print' | ./slap
# -- line 1: 'print' is not defined here. It is a word of 'terminal: say 'terminal platform first
```

| Platform | |
|---|---|
| `'terminal` | `print` and its like, `args`, `read-line` and `exit` |
| `'files` | files and directories |
| `'process` | other programs, and the environment |
| `'clock` | what time it is, and `sleep` |
| `'entropy` | random bytes from the system, for secrets |
| `'net` | sockets |
| `'window` | a window, its keys and mouse, and sound |

An import gives none of it on: a file that uses `print` asks for `'terminal` itself. A name that a platform gives can't be given again in that file, and in a file without it, `delete` or `exit` is a name like any other.

## errors

An error names the line, says what was expected and what arrived, quotes the line and marks the word. A word of the prelude fails at its call in your program:

```slap
[1 2] list 5 get (fail) else drop
-- line 1: fail got {'of 2 'place 5}

    [1 2] list 5 get (fail) else drop
                      ^^^^
```

Everything in this list is refused before the program runs:

- a value of the wrong type, a word that finds too few values, and branches that leave different types
- a key that a record may lack, and a tag that a `case` forgets
- a pile, stack or socket that is copied, dropped, left open, or handed back in the place of another
- a ref that would outlive its pile, or change what a list shares
- a loop that keeps a body or a ref which the next turn can't use
- a name that is given twice, or used where it can't be seen
- a word of a platform in a file that does not ask for it

```slap
{'x 1} 'y at drop
-- line 1: at: expected {'x int 'y 'a 'b}, got {'x int}.
   only one of them has 'y

    {'x 1} 'y at drop
              ^^
```

These stop a running program, with a message. Ints wrap at 64 bits.

- `fail`, `assert` on a `false`, and `expect` on two values that differ
- `slice` outside of what is there, and a push past the last slot
- division by zero, and a shift outside of 0 to 63
- an `exit` code outside of 0 to 255, a `sleep` outside of a day, and a `command` of no words or no time
- `itob` outside of 0 to 255, and `ftoi` of a float that no int holds
- `split` at an empty text
- `random` below 1, a year of `calendar` and the words on `posix` outside of 1900 to 9999, `entropy` outside of 1 to 256, a port outside of 0 to 65535, a colour outside of 0 to 3, and drawing before the first event
- a rate or a length that `play` can't take
- a stack that passes 512 MiB, or more than a million calls inside each other

## words

`[int int] [int]` reads: takes two ints, the last one from the top, and gives one. `'a` stands for any type, and `xs` in the text for a list, a pile, a stack or slots. The words with no type here take a body or several kinds of container.

### stack

| Word | Type | |
|---|---|---|
| `drop` | `['a] []` | |
| `dup` | `['a] ['a 'a]` | |
| `swap` | `['a 'b] ['b 'a]` | |
| `dip` | | `x (body) dip` runs the body under x |
| `apply` | | `(body) apply` runs it |

### numbers

| Word | Type | |
|---|---|---|
| `add` `sub` `mul` | `[number number] [number]` | both are ints or both are floats, and so is what comes out. They also take two [slots of one size](#arithmetic-on-slots) |
| `below` | `[number 8 slots number 8 slots] [bool 8 slots]` | `lt` for each two elements, of slots of any one size |
| `pick` | `[bool 8 slots 'a 8 slots 'a 8 slots] ['a 8 slots]` | `m a b pick` has a's element where m's is true, and b's elsewhere |
| `div` | `[number number] [number]` | of ints it rounds down when the divisor is above 0, so that the rest is never negative: `-7 2 div` is -4 and `7 -2 div` is -3 |
| `mod` | `[int int] [int]` | that rest, which is 1 for both |
| `quot` | `[int int] [int]` | C's division: `-7 2 quot` is -3 |
| `neg` `abs` | `[number] [number]` | |
| `inc` `dec` `sign` | `[int] [int]` | |
| `min` `max` | `[number number] [number]` | |
| `clamp` | `[number number number] [number]` | `x lo hi clamp` |
| `within` | `[number number number] [bool]` | `c 48 57 within` is whether c lies from 48 to 57, both ends in |
| `lt` `gt` `le` `ge` | `[number number] [bool]` | |
| `eq` `neq` | `['a 'a] [bool]` | any two values of one type, but no bodies |
| `true` `false` | `[] [bool]` | |
| `and` `or` | `[bool bool] [bool]` | both sides have run by then. `x (y) (false) if` runs y only when x holds |
| `not` | `[bool] [bool]` | |
| `band` `bor` `bxor` | `[int int] [int]` | bitwise |
| `shl` `shr` | `[int int] [int]` | `shr` brings in zeros. A shift by 64 or more stops the program |
| `random` | `[int int] [int int]` | `seed n random` gives the next seed and a number from 0 to n - 1. No source of secrets: `entropy` is |
| `floor` `round` `sqrt` `exp` `log` | `[float] [float]` | |
| `atan2` | `[float float] [float]` | `y x atan2` |
| `itof` | `[int] [float]` | |
| `ftoi` | `[float] [int]` | cuts toward 0 |
| `int-str` | `[int] [str]` | |
| `float-str` | `[float] [str]` | a text of 17 digits at most that reads back as the same float |
| `str-float` | `[str] [{'ok float 'no {}} either]` | a decimal number, and `'no` for any other text |
| `float-bits` | `[float] [int]` | the 64 bits of a float |
| `bits-float` | `[int] [float]` | |

An int never turns into a float by itself: `1 2.5 add` is refused, and its error names `itof` and `ftoi`.

### choosing and looping

| Word | |
|---|---|
| `if` | `test (yes) (no) if`, or `{(test) (body) ... (else)} if` |
| `when` | `test (body) when` |
| `while` | `(test) (body) while` |
| `for` | `n (body) for` runs the body with 0, 1 and so on up to n - 1 on top. A value under n goes from turn to turn |
| `case` | `{'tag (body) ...} case`, or `{1 (body) 2 (body) ... '_ (body)} case` by a number or a text, 200 of them at most |
| `ok` `no` `none` | `x ok` is `x 'ok tag`, `why no` is `why 'no tag`, and `none` is `{} no` |
| `then` | `opt (body) then` runs a body that gives an optional on what an `'ok` holds |
| `else` | `opt (body) else` takes what an `'ok` holds out, or runs the body on what the `'no` holds, for a value in its place |
| `assert` | stops the program on a `false` |
| `expect` | `got want expect` stops the program when they differ, and shows both |
| `fail` | `text fail` stops the program with a message, and any other value stops it with `fail got` and the value. So `opt (fail) else` takes what an `'ok` holds out, or stops with the reason. Any stack may follow it |

### containers

| Word | |
|---|---|
| `pile` `stack` `pack` | an empty one |
| `build` | `START (body) build` finishes the piles and stacks in START into lists, and each `pack` into a `packed` |
| `push` | `xs v push` |
| `push-ref` | `xs v push-ref` pushes v on a pile or a pack and leaves a ref to it on top |
| `pop` | `xs pop` gives an optional over what is left |
| `append` | `xs ys append` pushes each element of ys |
| `pour` | `xs ys 2 5 pour` pushes elements 2 to 4 of xs, an open pile or stack, onto ys, another one |
| `count` | `xs count` leaves xs under its length |
| `peek` | `xs i peek` leaves xs under an optional of element i |
| `put` | `xs v i put` stores v at place i and leaves xs under an optional |
| `len` `get` | of a list or slots: `xs len` and `xs i get` give the answer alone |
| `nth` | `xs i nth` is element i of a list or slots, and the program stops when there is none |
| `each` | `xs (body) each`. A value under xs goes from turn to turn |
| `each-at` | `xs (body) each-at` has the element's place above each element |
| `edit-at` | `xs (body) i edit-at` runs the body on element i, in place. A pile, a stack or slots |
| `update` | `xs (body) update` changes each element in place |
| `empty` | pops all of a stack |
| `ref` | `xs i ref` gives an optional ref |
| `load` `store` | `r load` and `v r store` |
| `view` | `pile view` leaves the pile under a list of what is there now. Such a pile is never changed again, and only grows |
| `copy-out` | `xs 2 5 copy-out` copies elements 2 to 4 of an open pile or stack |
| `list` | `[1 2] list` copies slots into a list |

The `'no` of `peek`, `get`, `put` and `ref` holds what was asked for and how many there are, as in `{'of 3 'place 5}`.

These take a list, so they work on a text too. The first three of them share it, and the others make a new list:

| Word | |
|---|---|
| `slice` | `xs 2 5 slice` is elements 2 to 4 |
| `take` `skip` | `xs n take` takes as many as there are |
| `split` | `"a,b" "," split`. The parts share the text |
| `join` | `["a" "b"] "," join` puts them together again |
| `map` `filter` | `xs (body) map` |
| `cat` | `xs ys cat` |
| `reverse` | |
| `sort` | `xs (before) sort`. The body says whether one element goes before another. Equal ones keep their order |
| `sort-by` | `people (.age) sort-by` puts the one with the least number first. Equal ones keep their order |
| `max-by` | `people (.age) max-by` is the one with the greatest number, as an optional, and the first of several. For the least, `(.age neg) max-by`. A NaN has no order, so neither word can place one |
| `seek` | `xs i (test) seek` is the first place from i on whose element passes, or the length of xs when none does. An i past the end comes back as it is |
| `any` `every` | `xs (test) any` and `xs (test) every` give a `bool`, and run no test after the element that settles it |
| `find` | `xs ys find` gives where ys first starts in xs, as an optional |
| `has` `starts-with` `ends-with` | `xs ys has` gives a `bool` |
| `sum` | of ints |
| `range` | `2 5 range` is `[2 3 4]` |
| `repeat` | `7 3 repeat` is `[7 7 7]`, and `"ab" 3 repeat "" join` is `"ababab"` |

```slap
"key: value" ": " find print                                --> 3 'ok
"a,b,,c" "," split print                                    --> ["a" "b" "" "c"]
["bb" "a"] list ('b let 'a let a len b len lt) sort print             --> ["a" "bb"]
"hello" (btoi 32 sub itob) map print                        --> HELLO
"  two words" 0 (btoi 32 neq) seek print                    --> 2
"2027" (btoi 48 57 within) every print                      --> true
```

### records, tags and types

| Form | |
|---|---|
| `let` | `x 'name let` or `x =name` |
| `def` | `'name x def`, which is `x 'name let` with the name first |
| `at` `of` | `r 'key at` or `r .key`, and `r 'key of` |
| `set` | `r value 'key set`. The new value may have another type |
| `with` | `r value 'key with` adds a field that r lacks: `{'a 1}` is `{} 1 'a with` |
| `edit` `ask` | `r (body) 'key edit` and `r (body) 'key ask` |
| `tag` | `x 'kind tag` or `x #kind` |
| `effect` | `[takes] [gives] (body) effect`, or `'name [takes] [gives] effect` before two words that call each other |
| `type` | `'name [T] type` |
| `import` | `"./file.slap" import` |
| `platform` | `'terminal platform` |
| `slots` | `4 slots` takes a written number |

`let`, `at`, `of`, `set`, `with`, `edit`, `ask` and `tag` take their name from the stack, as `swap` takes a value. So `'key` can stand elsewhere, as long as what it is can be known before the program runs: through a `swap`, or through a name of its own. `ask` needs its body and then `'key`, or a name that holds it, right before it. A body that gets its name this way is a value, so `apply` runs it.

```slap
'age =field
{'name "Ann" 'age 41} =ann
ann field at print                          --> 41
ann (inc) field edit print                  --> {'age 42 'name "Ann"}
```

A word can't take the name as an argument, since its type is found before any call of it.

### text and bytes

| Word | Type | |
|---|---|---|
| `itob` | `[int] [byte]` | 0 to 255 |
| `btoi` | `[byte] [int]` | |
| `str-utf8` | `[str] [{'ok str 'no int} either]` | the text itself when all of it is UTF-8. `'no` holds the place of the first byte that is not |
| `show` | `['a] [str]` | the text of any value, for a message. A text is itself when each byte is printable ASCII, and its numbers otherwise, so a stranger's text can't forge a line of a log. |

### dates and reasons

These work on what they are given, so no platform has them.

| Word | Type | |
|---|---|---|
| `posix-utc` | | the fields of a moment at UTC, as `datetime` of `'clock` has them. A moment is the milliseconds since 1970, as `posix` gives it |
| `utc-posix` | `[int int int int int int] [int]` | `2027 0 31 18 30 0 utc-posix` is the moment of those fields at UTC. One past its end is carried over into the next, as in `calendar` |
| `calendar` | | `2026 9 23 calendar` gives that day at midnight as such a record. A day past the end of its month is one of the next. The years 1900 to 9999 work |
| `is-missing` | `[str str] [bool]` | `why path is-missing`: whether `'no` came because the path names no file |

## platforms

What reaches outside of a program is a word of a platform, and a file has the words of those that it asks for. In every other file their names are free.

### `'terminal platform`

| Word | Type | |
|---|---|---|
| `print` | `['a] []` | `show say` |
| `say` | `[str] []` | the bytes as they are, and a new line |
| `out` | `[str] []` | the bytes as they are |
| `warn` | `[str] []` | a line on stderr |
| `args` | `[] [str list]` | what follows `slap` on the command line |
| `read-line` | `[] [{'ok str 'no {}} either]` | the next line of stdin without the newline, though a CR before it stays, and `'no` after the last. The program must come from a file, `slap --run prog.slap` |
| `exit` | | `2 exit` ends the program with that exit code, 0 to 255. Any stack may follow it, as with `fail` |

### `'files platform`

| Word | Type | |
|---|---|---|
| `read` | `[str] [{'ok str 'no str} either]` | a file of 256 MiB at most |
| `read-at` | `[str int int] [{'ok str 'no str} either]` | `path from n read-at`: n bytes of a file of any size, from a place on, 256 MiB at most. Past the end there are fewer, or none |
| `write` | `[str str] [{'ok {} 'no str} either]` | `path text write` replaces the file whole, so a crash leaves the old one |
| `ls` | `[str] [{'ok str list 'no str} either]` | the names in a directory, in the order that the system gives them |
| `delete` | `[str] [{'ok {} 'no str} either]` | a file, a link or an empty directory. A link with a `/` at its end is the directory that it leads to |
| `make-dir` | `[str] [{'ok {} 'no str} either]` | a directory, and each one on the way to it. One that is there already is fine |
| `file-info` | `[str] [{'ok {'size int 'changed int 'dir bool} 'no str} either]` | `'changed` is a moment, as `posix` gives it |

### `'process platform`

| Word | Type | |
|---|---|---|
| `command` | `[str list str int] [{'ok {'code int 'out str 'err str} 'no str} either]` | `["git" "status"] list "" 5000 command` runs a program with these words, a text on its stdin and 5000 ms at most. No shell reads the words |
| `env-var` | `[str] [{'ok str 'no {}} either]` | an environment variable |

### `'clock platform`

| Word | Type | |
|---|---|---|
| `millis` | `[] [int]` | a clock that never goes back |
| `sleep` | `[int] []` | waits so many milliseconds |
| `datetime` | | the local time as `{'year 'month 'day 'hour 'minute 'second 'weekday 'yearday 'dst}`. Months and weekdays count from 0, and Sunday is 0. `'dst` is a `bool` |
| `posix` | `[] [int]` | now, as milliseconds since 1970 at UTC: what a file keeps of a moment. `time.slap` reads and writes it as a text |
| `posix-local` | | the fields of such a moment on a clock here, as `datetime` has them |

### `'entropy platform`

| Word | Type | |
|---|---|---|
| `entropy` | `[int] [str]` | so many random bytes from the system, 1 to 256, which nobody can guess |

### `'window platform`

A window is a stream of events. It needs `slap-sdl`, or `--headless`:

```slap
'window platform
{'x 0}
({'keydown (drop (8 add) 'x edit) 'tick (drop 0 clear 'x of 50 1 1 3 rect) '_ ()} case) events
drop
```

| Word | Type | |
|---|---|---|
| `events` | | `state (body) events` runs the body on each event until the window is closed. The state lies under the event |
| `event` | | the next event as `'ok`, or `'no` once the window is closed |
| `rect` | `[int int int int int] []` | `x y w h colour`. The colours are 0 for black to 3 for white |
| `clear` | `[int] []` | the whole canvas in one colour |
| `play` | `[int str] []` | `rate pcm play` puts 16-bit little-endian stereo after what the speakers still have. An empty text stops them |
| `queued` | `[] [int]` | the bytes that the speakers have not taken yet |

The events are `'tick int` for each frame, `'keydown int`, `'keyup int`, `'text str`, `'mousedown`, `'mouseup` and `'mousemove` with `{'x int 'y int}`, and `'resize` with `{'w int 'h int}`, which comes first.

### `'net platform`

A socket has one owner, as a pile has, and a program that could end with one open is refused. The words that take one leave it under their answer.

```slap
'net platform
4321 listen (fail) else accept (fail) else "hi\n" send (fail) else drop close close
```

| Word | Type | |
|---|---|---|
| `listen` | `[int] [{'ok listener 'no str} either]` | on this machine only |
| `accept` | `[listener] [listener {'ok socket 'no str} either]` | waits for a client |
| `connect` `connect-tls` | `[str int] [{'ok socket 'no str} either]` | `host port`, within 10 s |
| `recv` | `[socket int] [socket {'ok str 'no str} either]` | at most so many bytes, and an empty text at the end. It waits 30 s |
| `send` | `[socket str] [socket {'ok {} 'no str} either]` | all of it, within 30 s |
| `close` | | a socket or a listener |

A TLS socket checks the server's certificate against the system's store. A path or a host that holds a NUL byte gives `'no`.

## programs

A program is one file, and it imports the others:

```slap
"./examples/lib/nodes.slap" import
"./examples/lib/json.slap" import
"[1, 2, 3]" jd-int jd-list jd-run (fail) else sum print     --> 6
({} d-succeed "x" jd-int jd-field ('x with) d-and "y" jd-int jd-field ('y with) d-and) =point-in
"{\"x\": 1, \"y\": 2}" point-in jd-run print                     --> {'x 1 'y 2} 'ok
```

The libraries take their shape from Elm's packages. A codec says once how a record reads and writes, and a dict is a value once its `build` ends:

```slap
"./examples/lib/json.slap" import
"./examples/lib/codec.slap" import
"./examples/lib/dict.slap" import
"./examples/lib/strings.slap" import
(c-record "x" c-int (.x) ('x with) c-field "y" c-int (.y) ('y with) c-field c-end) =c-point
"{\"x\": 1, \"y\": 2}" c-point .in jd-run (fail) else print       --> {'x 1 'y 2}
{'x 3 'y 4} c-point .out apply json-render print                --> {"x":3,"y":4}
dict-new ("the cat and the dog" words (0 (inc) dict-edit) each) build =COUNTS
COUNTS "the" dict-get print                                     --> 2 'ok
COUNTS .keys print                                              --> ["the" "cat" "and" "dog"]
```

Parsers, generators and CSV combine in the same way:

```slap
"./examples/lib/nodes.slap" import
"./examples/lib/json.slap" import
"./examples/lib/csv.slap" import
"./examples/lib/parser.slap" import
"./examples/lib/random.slap" import
"./examples/lib/url.slap" import
({} d-succeed "name" jd-str jd-field ('name with) d-and "age" csv-int jd-field ('age with) d-and) =person
"name,age\nAnn,41\n" person csv-run print                       --> [{'age 41 'name "Ann"}] 'ok
("/blog/" p-token p-int (swap drop) p-keep) =post-route
"https://a.com/blog/42?q=x" url-parse (fail) else .path post-route p-run print     --> 42 'ok
"/blog/x" post-route p-run print      --> "line 1, column 7: expected an int, found "x"" 'no
({} r-constant 1 6 r-int ('a with) r-and 1 6 r-int ('b with) r-and) =two-dice
1 two-dice r-step print drop                                    --> {'a 3 'b 4}
```

Rows of CSV or JSON join by a key, and each word on lists sums up a group:

```slap
"./examples/lib/rows.slap" import
"./examples/lib/time.slap" import
[{'name "ant" 'zoo "a"} {'name "bee" 'zoo "b"} {'name "cat" 'zoo "a"}] list =animals
[{'id "a" 'city "Rome"}] list =zoos
animals (.zoo) zoos (.id) intersect (=p p .left .name " in " cat p .right .city cat) map print    --> ["ant in Rome" "cat in Rome"]
animals (.zoo) zoos (.id) exclude (.name) map print              --> ["bee"]
animals (.zoo) (len) group-by print                              --> [{'key "a" 'value 2} {'key "b" 'value 1}]
"2027-01-01T10:00:00-08:00" iso-posix (fail) else 14 DAY mul add posix-iso print     --> 2027-01-15T18:00:00Z
```

A web server is a body that makes a reply of each request, and a command line is described like a record:

```slap
"./examples/lib/cli.slap" import
"./examples/lib/web.slap" import
(=r r .path {"/" (200 "<h1>Hello</h1>" html-reply) '_ (404 "no such page" text-reply)} case) =answer
("hello" "greets each visitor" cli "PORT" "where to listen" cli-int ('port with) cli-arg) =asks
["80a"] list asks cli-parse {'no (print) 'help (drop) 'ok (.port "hello" (answer) serve-web)} case
--> PORT: expected a whole number, got 80a
```

A path starts with `./` or `../`, from the directory of the file that says it, or from the working directory in a pipe and in the shell. `import` brings in each name that the file defines outside of all brackets, but not what that file imports itself. A name that is here already is an error, and so are two files that import each other. A file runs once, however many import it, and it leaves nothing on the stack.

```bash
./slap todo.json add buy milk < examples/todo.slap
```

The first lines of each file say what it does and how to run it. A file that ends in `-run.slap` runs its library or its app without a window and tests it. The words of an app that has one are in a `-words.slap`, since importing the app itself would open its window.

### libraries, in `examples/lib/`

| File | |
|---|---|
| `web.slap` | a web server of one body, which makes a reply of each request |
| `cli.slap` | the arguments and options of a command line as a record, with its `--help` |
| `http.slap` | reads requests and responses, `https-get`, and what a small server shares, such as cookies |
| `reader.slap` | reads a text or a file's bytes, and keeps the first reason that it can't be read |
| `nodes.slap` | the values that JSON, CBOR and XML share |
| `json.slap` `cbor.slap` `xml.slap` | readers, decoders in Elm's way, and writers |
| `rss.slap` | RSS and Atom feeds |
| `flac.slap` `mp3.slap` `wav.slap` | decoders to 16-bit stereo, a chunk at a time |
| `midi.slap` | reads and writes MIDI files, gives each part a font and a sound, and makes the notes that `synth.slap` plays |
| `synth.slap` | plays such notes through SoundFonts of any size into 16-bit stereo, with a hall and a limiter: `song fonts render-midi` |
| `formats.slap` | small tile, font, image and compression formats: icn, chr, nmt, gly, ufx, tga and ulz |
| `png.slap` | reads PNG images of 8-bit RGB or RGBA, and zlib streams |
| `keys.slap` | names for the arrows and the other keys that type no letter |
| `ui.slap` | measures, wraps and draws text in the fonts of `fonts/` |
| `deck.slap` | reads Decker's decks into cards, widgets, images and sounds, and writes them as Decker does |
| `decker.slap` | uses such a deck: draws its cards, runs its scripts, and takes clicks and keys |
| `dict.slap` | values under keys that are texts, and sets of texts |
| `csv.slap` | CSV, read row by row with `json.slap`'s decoders, and written |
| `parser.slap` | small parsers that combine, for a small language, a path or a line that somebody types |
| `url.slap` | takes http and https URLs, their queries and paths apart, and makes them |
| `random.slap` | generators of random values: `r-int`, `r-pick`, `r-weighted`, `r-shuffle`, and records and lists of them |
| `lists.slap` | `map2`, `scan`, `filter-map`, `partition`, `chunks`, `windows`, `group-while`, `unique`, `gather-by` and more |
| `rows.slap` | lists of records joined by a key, as `intersect`, `diff`, `exclude` and `union`, and summed up by one with `group-by` |
| `stats.slap` | `mean`, `median`, `percentile`, `deviation`, `line-fit` and the like |
| `time.slap` | ISO 8601 texts of a moment, and `DAY` and the like to add to one |
| `uuid.slap` | UUIDs, and tokens that nobody can guess |
| `codec.slap` | one description of a record that both reads and writes it, as JSON or CBOR |
| `state.slap` | the file in which an app keeps its state |
| `strings.slap` | `words`, `trim`, `lines`, `lower`, `pad-left` and the like |
| `source.slap` | reads a program of slap, and what it imports, as a tree |
| `checker.slap` | the type checker of slap, for `slap.slap` and `compiler.slap`: it takes and refuses what `slap` does, in the same words, and leaves a plan of the program |
| `qbe.slap` | programs for [QBE](https://c9x.me/compile), a back end for compilers, as values, and their text |
| `llvm.slap` | the same for [LLVM](https://llvm.org/docs/LangRef.html) |
| `arm64.slap` `x86.slap` `riscv.slap` | instructions of 64-bit machines as values, their text for an assembler, and their machine code |
| `args.slap` | the file that an argument names, for the programs in `utils/` |
| `uxn.slap` `lua.slap` `dusk.slap` `lil.slap` `scrap.slap` | the five machines below |

```bash
./slap <<'END'                                       # [2 3 4] 'ok
'terminal platform
"./examples/lib/nodes.slap" import
"./examples/lib/json.slap" import
"{\"a\": [1, 2, 3]}" "a" jd-int (1 add) d-map jd-list jd-field jd-run print
END
```

### with a window

`gradient`, `ant`, `life`, `dots`, `snake`, `fish`, `flock`, `maze`, `raycast`, `chip8`, `zoom`, `fonts`, `scratch` and `clock-app` take no file: `./slap-sdl < examples/snake.slap`. These keep one:

| File | |
|---|---|
| `feed-app.slap` | a feed reader. It fetches each feed over https |
| `cal-app.slap` | a calendar with events |
| `book-app.slap` | a reader for a text file, which remembers your place |
| `audio-app.slap` | a player for a directory of mp3, flac and wav |
| `midi-app.slap` | gives each part of a MIDI file a SoundFont, a preset, gain, pan and reverb, and plays it into a WAV |

```bash
./slap-sdl state.cbor book.txt < examples/book-app.slap
```

### in a terminal

| File | |
|---|---|
| `kv-server.slap` `kv-client.slap` | a key/value store over TCP, with a snapshot on disk |
| `serve.slap` `wiki.slap` | a file server, and a wiki over text files |
| `fetch.slap` | a small curl |
| `feed.slap` | prints a feed |
| `todo.slap` | a list in a JSON file |
| `banner.slap` `plasma.slap` | text as ASCII art, and a picture |
| `slap.slap` | slap itself: it checks the types of a program and runs it, and can run itself. It has no windows, sound, sockets or words for the system |
| `compiler.slap` | turns a program into one for [QBE](https://c9x.me/compile), and so into a program of the machine. It has all of slap, and can compile itself |
| `utils/` | `cat`, `wc`, `head`, `grep`, `uniq` and `sort` |
| `euler/` | [Project Euler](https://projecteuler.net/), 1 to 52 |

```bash
./slap 4321 kv.snap < examples/kv-server.slap
./slap 8080 examples/wiki-pages < examples/wiki.slap     # http://localhost:8080
./slap example.com 443 / -s < examples/fetch.slap
./slap examples/euler/1.slap < examples/slap.slap
make slap-native FILE=examples/euler/1.slap && native/1
```

### five machines

`uxn.slap` runs [uxn](https://100r.co/site/uxn.html) ROMs. `lua.slap` runs Lua in pico8's dialect, pico8 carts, and tic80 carts that are Lua text. A pico8 number is 16.16 fixed point. A tic80 cart has Lua 5.3's 64-bit ints and floats, `math`, `string` and `table`, but no varargs, `goto`, metatables, `pcall`, coroutines, `_G`, `debug`, `string.pack` or `math.cosh` and its like. A word it lacks is refused by name. `dusk.slap` is the small ARM that [Dusk OS](http://duskos.org) runs on under POSIX, and a text of Forth runs in it. Dusk's source is not here: `make posix/fs.tar` in a copy of it makes the disk once. `dusk-sdl.slap` shows Dusk's editor and console in a window, in 4 greys, about 5 s after it starts: control and Return run the line under the caret, and `bye` closes it. `lil.slap` runs Lil, the language of [Decker](https://beyondloom.com/decker). It has the whole language, and a host gives a program its interfaces, as the head of the file shows. `deck.slap` reads a deck and writes it back, byte for byte what Decker writes, and runs none of its scripts. `decker-sdl.slap` opens a deck in a window, in 4 greys, to click through as in Decker itself. It changes no file, and `decker.slap` lists what of Decker is not here. `scrap.slap` runs [scrapscript](https://scrapscript.org) with the standard library and the modules of a copy of scrap, and prints each value and most errors as scrap does. `scrap-infer.slap` prints the type of a program, or its type errors: it runs scrap's own checker, which is scrapscript. A task is a value that prints.

```bash
./slap-sdl game.rom < examples/uxn-sdl.slap
./slap game.rom 60 < examples/uxn-run.slap        # the screen after 60 frames, as text
./slap-sdl cart.p8 < examples/lua-sdl.slap       # or a tic80 cart, cart.lua
./slap cart.p8 60 < examples/lua-run.slap
./slap path/to/duskos '."hello"' < examples/dusk-run.slap
./slap-sdl path/to/duskos < examples/dusk-sdl.slap        # Dusk's own screen
./slap prog.lil < examples/lil-run.slap
./slap path/to/scrap prog.ss < examples/scrap-run.slap        # its value
./slap path/to/scrap prog.ss < examples/scrap-infer.slap      # its type
./slap-sdl tour.deck < examples/decker-sdl.slap
```

The first two are checked against other implementations, pixel for pixel. `make test-uxn-refs` compares uxn with [raven](https://github.com/mkeeter/raven)'s reference renders, checks that still ROMs stay still and moving ones move, and says how fast a busy one runs. The carts of `tests/pico8` and `tests/tic80` have renders from [zepto8](https://github.com/samhocevar/zepto8) and tic80 itself. `python3 tests/dusk-refs.py path/to/duskos` compares what Dusk prints with its machine in C: random instructions, lines of Forth and all of Dusk's own tests. It also types and clicks in both, and compares the pictures. `python3 tests/decker-refs.py path/to/decker` does the same with Lil in C: Decker's own tests and random programs, and then Decker's own decks and random ones, read and written. Last it clicks, drags and types in each deck of Decker's in both, and compares each picture and each sample of sound. `python3 tests/scrap-refs.py path/to/scrap` runs scrap's own table of answers and random programs in both.

## building

It needs a C compiler that knows gcc's labels as values, such as clang or gcc, and OpenSSL. A window needs SDL2, and a web page needs [emscripten](https://emscripten.org) and no OpenSSL.

```bash
make slap
make slap-sdl
make slap-wasm FILE=examples/scratch.slap
make slap-native FILE=examples/snake.slap    # needs qbe
make clean
```

`slap-native` writes a program of the machine, `native/snake`, which needs no slap. It does what `./slap` does with the same file, error for error, and several times as fast. What differs: calls take 512 MiB in place of 64, so a word with many values may call itself deeper, and past that the error names no word. A NaN may have another sign, which only `float-bits` shows. And QBE's time grows with the square of a word's length, so a file of many thousand lines outside of all words takes it minutes.

`slap-wasm` writes `scratch.html`, `scratch.js` and `scratch.wasm`, in the frame of `shell.html`. On a page a stack takes 64 MiB instead of 512, and `'net platform`, `'process platform`, `read-line` and `sleep` are refused.

## testing

```bash
make test             # everything that needs no network, in parallel. It fails past 10 s
make test-slow        # the TCP timeouts
.githooks/pre-push    # the time budgets, the audio app in real time, the two checkers, and the network
make status           # what the last pre-push found on the network. 1.0 is the least that passes
python3 tests/run_slap.py 1000 1500      # 500 random programs
```

- `tests/run_slap.py` runs each program on two builds, `slap` and `slap-asan`. The second overwrites what a program releases and checks each read and write, so a hole in the checker shows. It also holds the refusals, the shell's lines, the windows, and random programs whose answers it knows.
- `tests/expect.slap` holds the language's own assertions, and `tests/scale.slap` inputs that are large.
- The other `tests/run_*.py` drive the programs from outside: servers over sockets, tools against the system's own, decoders against their formats.
- `tests/checker-refs.py` runs the checker of `slap.c` and `examples/lib/checker.slap` on the same programs. They must agree on each, in the same words.
- `tests/asm-refs.py` gives random instructions of `arm64.slap`, `x86.slap`, `riscv.slap` and `llvm.slap` to LLVM, which must make the same bytes of them, and refuse the same ones.
- `tests/compiler-refs.py` compiles the compiler with itself, and then runs the same programs compiled and in `slap`. Each must print, fail and exit alike.
- `tests/suite.py` runs them all, and each `slap` sample of this readme.

`make test` runs the windows only where SDL2 is installed, and none of them opens one. Commits need jj, gitleaks, shellcheck and qbe. Enable the hooks once per clone:

```bash
git config core.hooksPath .githooks
```

`.githooks/pre-commit` runs `make test`, and `.githooks/pre-push` the slow checks before each `jj push`, for which it also needs SDL2, emscripten, node and LLVM. What it finds on the network goes to `.status.json` with the commit, and `make status` fails when that is not the commit on `origin/main`.

## design notes

The language follows [Goose](https://aardappel.github.io/goose/)'s memory: many stacks, no heap, and references that the compiler checks.

### memory

- `NOTE:` A pile never shrinks, and a stack does. Alternative: one growing kind, with `pop` allowed while no ref is used later. It takes a liveness check through every loop and word.
- `NOTE:` A pack is a container of its own, and a program picks it. Alternative: pack each pile of an `either`. Every `get` then walks from the start, or each pile keeps a table of places.
- `NOTE:` A ref into a pack never meets one into a pile or a list, since `load` reads the two in different ways. Alternative: a mark in each ref that says which it is. Each `load` then tests it.
- `NOTE:` Nothing stores through a ref into a pack. Alternative: let a `store` keep the tag that is there, and stop the program otherwise. The distance to another element could still need more bytes than it has.
- `NOTE:` A list never changes. Alternative: change it in place. It needs a borrow checker, since names share it. So a pile that `view` reads is never changed by `put` or `store`, and only grows.
- `NOTE:` Slots say how many in their type, so `4 slots` takes a written number. Alternative: a length known only at run time. The value's size would then be unknown when the stack is planned.
- `NOTE:` `read` takes half a stack at most, since what it gives lies on one of 512 MiB, and a program can then hold it once more. A longer file is a `'no`. Alternative: open files as values, with words to seek, read and close. A file is then one more thing with an owner that the checker follows. `read-at` names the file each time, which costs an open and a close for each part, some 10 microseconds.
- `NOTE:` A body releases what it made, unless it hands back a list, a ref or a body, or stores one into a pile from outside. Alternative: lifetimes on each list type. They release sooner, but each signature carries them. The cost here is a loop that touches a pile of lists each turn: it keeps its scratch until the build ends. Read a finished dict by name, not from the stack, and the loop releases again.
- `NOTE:` An `edit` leaves its record in place when its body uses only the field, and `append` is one block copy. Alternative: move the record each time. The state of a large program is one record, so each read of a field then costs the whole record.

### refs

- A ref is one word, an address. In an effect, `node ref` points into the pile there whose elements are nodes. When the effect has no such pile, or the word reads the ref by a name from outside it, the word can load from the ref and not store. After `build` a ref only loads. Two refs of one type in an effect point into one pile. A word with an effect may hand back a ref into a list that it made, and then its caller can only load from it.
- `NOTE:` A ref into a list and a ref into an open pile may meet in one value, as in `test (r) (old) if`. Then nothing may `store` through a ref into that pile. Alternative: refuse the meeting. A loop could then not collect a ref while its pile is open.
- `NOTE:` The checker walks a loop's body twice, the second time with new piles and new names. So what one turn keeps is checked as what the next turn finds: `none [1 2 3] ('i let drop (i print) ok) each` keeps a body whose names have new values, and is refused. Alternative: one walk, and a rule for each kind of thing that a turn can keep. A rule that is forgotten is a hole.
- `NOTE:` Which pile a ref, a view or a pile belongs to is checked where a word is called, with the piles that it gets there. A word that nothing calls is checked once, against the piles that its effect names, or with nothing known of them. Only one that takes a body and has no effect is then checked for its types alone. Alternative: piles in the general type of each word. Each type then needs a rule for how its piles are copied, made general and finished.
- The refs in a type that contains itself all point into one pile, and such a type can't have a type variable.

### words and bodies

- `NOTE:` Words are written out at each call with concrete types, or compiled once for each set of types when they say their effect. Alternative: tags at run time. They cost a header on each value. The cost here: which body runs must be known before the start, so an `if` cannot choose between two bodies. A program that grows past a million words, or eight million types, is refused.
- `NOTE:` A body runs on the stack of the word that takes it, so under its arguments it finds what that word keeps there. `pile (9 push [3 1 2] list ('b let 'a let a push a b lt) sort print) build print` prints `[1 2 3]`, then `[9]`: the pushes went to a pile of `sort`, which drops them. Alternative: hide what lies under a body's arguments, unless the word says otherwise. A fold is an `each` whose body takes the value under the list, so most words that take a body would need to say it.
- A word with an effect can read only names that are bound before the effect line, so its constants stand above it.
- A decoder or a codec that is built and then named works in one place only, since its types are settled there: write `("a" jd-int jd-field) 'a-of let`, a body that builds it at each use.
- Each open pile or stack takes one of 32 stacks, and a call takes those of the word that it calls.
- `NOTE:` `=x`, `.x` and `#x` are read as `'x let`, `'x at` and `'x tag`, so nothing past the parser knows of them. Alternative: only the long forms. It costs a token in fourteen of the programs here.
- `NOTE:` `'name x def` is read as `'name x swap let`, so it has no rule of its own. Alternative: a block, `{'a (...) 'b (...)} lets`. It looks like a record and is none, and it says what it is only at its end. Second alternative: a mark in front, as `a= (...)`. It would be the one mark that acts on what follows, and it can't say where a value ends.
- `NOTE:` `add`, `sub` and `mul` take slots, and `below` and `pick` stand for `lt` and `if` there. Alternative: arithmetic on lists. It reads as well, but each step makes a new list, and a body gives none back before it ends. Second alternative: a word for each loop, as `dot`. Four loops here wanted four such words.
- `NOTE:` `below` is not `lt`. Alternative: `lt` for both. It would give a `bool` or slots of them by what it takes, and then `max`, `clamp` and `sort` have no one type.
- `NOTE:` A `bool` is a type of its own, one word that is 0 or 1 inside. Alternative: 0 is false and every other int is true. It saves a `0 neq` at each test of a bit, but `n 2 band 1 eq m lt` then means something, and a record's `'open` says nothing of what it holds.
- `NOTE:` No word runs different code for a pile and for a container of your own. Alternative: clauses by the kind of a value, as `generic` had. A word that used one was checked only where it was called, and no program wanted it. Pass the word that differs as a body.

- `NOTE:` An effect is a claim that the checker proves, and it also has its word compiled once, if that can be. Alternative: a mark for that, as an effect before the body. Who writes the word then has to know that it is long and called often, and a program of many words without the mark passes the limit of a million. Second alternative: every effect does so. A word could then not say what it does and take a body, or hand back a pile.
- `NOTE:` The name of a field is known before the run. Alternative: look it up during it. A record is then a table, and each `at` costs a search. Second alternative: a type for each symbol, so that a word could take one. Each error about a symbol would then show such a type.
- `NOTE:` An effect names no arguments. Alternative: `['x int 'y int]`, which would bind them too. The body then depends on its type, and a record looks the same.
- `NOTE:` An effect says by its types alone which pile a ref points into, and a word gives its piles back in the order it took them. So one that swaps two piles of one type, or takes two refs of one type into two piles, or two values of a type that names itself and holds such refs, goes without an effect, or takes them as `'a` and `'b`. Alternative: names for piles. No word here needed one to be read.

### words of the prelude

- `NOTE:` `add`, `lt` and their like take two ints or two floats, and what a word leaves open, as `(add) 'plus let` does, its call decides. A number that no call decides is an int. Alternative: a word for each, as `fadd`. The names double, and a word over both needs two copies.
- `NOTE:` `count` and `peek` leave what they look at, since a pile can't be named or copied, and `len` and `get` give the answer alone. Alternative: one word that does either, by the kind of container. The stack that a word leaves would then hang on a type.
- `NOTE:` What is outside a container is a `'no` that holds the place and the length. `nth` is `get (fail) else`, for a place that the program worked out itself. Alternative: no such word. Four libraries then each defined it under a name of their own. `peek`, `put` and `ref` keep the long form, since they leave what they look at too.
- `NOTE:` A `case` by a number or a text is read as a name and the `{...} if` that compares it with each value in turn, so nothing past the parser knows of it. Alternative: a jump table for numbers. It is faster with many clauses, and a second kind of `case` in the checker and the code. A program that needs the speed turns the number into a tag, as `uxn.slap` does.
- `NOTE:` No word turns the stack beyond `dup`, `drop`, `swap` and `dip`: a name reads better than `rot`. Alternative: `over`, `nip` and `rot`. Most lines that used them read shorter with a name.
- `NOTE:` A dict is a library over piles, `examples/lib/dict.slap`, and no word of the language. The key/value server and Lua each hold their own, since one deletes and one keeps an order. Alternative: one dict in the prelude. It would carry both, and every program would compile it.
- `NOTE:` `float-str` and `str-float` are C's. Alternative: slap over `exp` and `log`. It is off in the last digits.
- `NOTE:` Each conversion has a word of its own, named from its source to its result, and `show` gives the text of any value for a message. Alternative: one `str` that takes any value. A program then prints a text of bytes in one way or another, as its bytes fall.
- `NOTE:` `calendar` is C's `timegm`. Alternative: days from a date in slap, for any year. It costs date arithmetic written by hand, where `timegm` is the established routine.
- `NOTE:` A moment is an int of milliseconds, and only `posix-local` knows the time zone of the machine. Alternative: keep the fields of `datetime`. They name another moment in each zone, and twice a year two or none here.
- `NOTE:` `random` keeps its seed in the program, `(6 random swap) 'seed edit`, and starts from `millis`. Alternative: a primitive that hides it. A run could then not be repeated in a test.

### platforms

- `NOTE:` What reaches outside of a program comes from a platform that the file asks for. Alternative: words that are always there, as until v2.3. Each of their names is then taken from every program, and nothing but a reading of all of it says whether a program can delete a file.
- `NOTE:` `print` is no exception, so a program of one line has two. Alternative: keep the few that most programs use. A file's first line then says less than all that it can touch.
- `NOTE:` A file asks for several platforms, and they are all part of slap. Alternative: one platform for each program, built apart, as in Roc. It needs a way to load C, and the run time trusts each type that the checker proves: a platform that says a wrong one would damage memory.
- `NOTE:` A platform is named by a symbol, `'files platform`, and a file by a path, `"./files.slap" import`. Alternative: `"files" import`. A path that is relative then has an exception.

### windows and sound

- `NOTE:` With no event waiting, `event` shows the canvas, waits for the next frame and gives `'tick`. Alternative: words that take over the loop and call a body for each kind of event. An emulator that must finish a slow step first then keeps its own copy of what came meanwhile.
- A program with a window is one file: its words, then `(... case) 'react let`, then the state and `(react) events`. `--headless` runs it on any build.
- `NOTE:` `play` takes any rate, and SDL converts it. Alternative: 44.1 kHz only. It costs a resampler in each decoder, or tracks at 48 kHz refused.
- `NOTE:` A decoder gives a track in chunks, and `play` queues each after the last, so a track sounds once its header is read: `flac-open`, then `flac-next` until it gives an empty text. Alternative: decode the whole track before it plays. It costs the wait. `flac-decode` gives a whole file, of 256 MiB of audio at most.

### how programs keep their memory flat

- A program that runs for months keeps what changes in a `stack`, since a pile never shrinks. The key/value server's text lies in one `byte stack`, and it packs that once most of it is dead.
- `NOTE:` An app's state holds no list, so its loop releases what each turn makes. The calendar's events lie in a `stack`, each with the place of its text in a `byte pile`. Alternative: each event with its own `str`. The loop would then keep the scratch of every frame.
- A decoder's state is a plain record of numbers and slots, and the file goes beside it: `file decoder flac-next`. With the file in the record, a player's loop would carry a list from turn to turn, and would keep all the audio that it has played.
- `NOTE:` `audio-app` gives each track a call of `session`, with an event loop of its own, so the track's file goes when the call ends. Alternative: one loop, with the file in its state. It would keep every track that it has played.
- `NOTE:` `feed-app` wraps the open item's text again at each key and each redraw. Alternative: keep the lines in slots or a pile, as numbers into the text. It saves a wrap of 4 KiB, and costs a second layout to keep right when the window changes.
- `decker-sdl` runs a deck for half a minute, packs what its scripts can still reach into one text, and goes on from that in a new world. So the pictures, lists and scopes that they left go. Where that text would be too long, it goes on in the same world and waits longer for the next try. `decker.slap` says at its end how.
- `NOTE:` `slap prog.slap` is no way to run a program, since the first word after `slap` has always been the program's own argument. `--run` says it. Alternative: take a word that names a file. `slap notes.txt < wc.slap` then means something else once `notes.txt` is there.
- `NOTE:` `command` always takes its most milliseconds. Alternative: wait for ever when none are given. One program that hangs then holds a server that runs it.
- A reply's header and body go out in two sends. One text of both would copy the file.
- An app reads its file again at each save and makes its one change to that, so two windows on one file keep each other's entries. An app that can't read its file stops, since the next save would write over it.

### libraries

- `NOTE:` A JSON value is a list of nodes in reading order, each with the number of nodes that it spans, so a part of a document is a slice, and a decoder copies nothing. Alternative: a type that contains itself behind `list`. A part is then as cheap, but the reader needs an open pile for each level of nesting.
- A decoder that takes decoders is a word that takes bodies and gives one, so nothing is made at run time.
- `NOTE:` A word of Elm's packages that every program may use, such as `repeat`, `sort-by` and `max-by`, is a word of the language once several programs here had written it. The others are in libraries, by what people reach for. Alternative: whole modules in the prelude, as Elm's core has them. Names never shadow, so each word is then taken from every program.
- `NOTE:` `parser.slap`, `csv.slap` and `url.slap` refuse what they don't read whole: text after the parser's end, a row that is longer or shorter than the header, a host with a user name. Alternative: Elm's, which leaves the rest be or gives `Nothing`. The program then never hears why.
- `NOTE:` An app reads and writes its state through one codec. Alternative: a decoder and a writer beside each other, as before. They name each key twice, and a key that only one of them knows loses what it holds.
- `NOTE:` A summary in `rows.slap` is a body on the whole list of a group, so each word on lists is one. Alternative: reducers that take a row at a time and combine, as in Acadia. They save the lists, and need a second word for each of `len`, `sum` and `max-by`.
- `NOTE:` A pixel is a byte, so an image is a `str`. Alternative: an int each. It takes eight times the memory, and saves a `btoi` where a program adds pixels up.
- `NOTE:` An import brings all names of a file in as they are. Alternative: names that carry their file, as in `json.parse`. It costs every line that uses a library, and `.x` is a field here. So where two libraries used one name, it starts with the library's own, as `flac-byte` does, and a test imports them all at once.
- `NOTE:` A file sees only what it imports itself. Alternative: also what its imports import. A library could then not change what it uses without breaking the programs above it.
- `NOTE:` An import is relative to its own file, never a search path. Alternative: a list of directories. The same program then means something else on another machine.
- `NOTE:` A meta event of a MIDI file may have any type up to 255, as real files do. Alternative: refuse a type past 127, as the standard says. A file that any player opens would then not open.
- `NOTE:` `synth.slap` is TinySoundFont's synthesizer in slap. Alternative: tsf.h in `slap.c`, as before. It renders some 16 times as fast, a minute of piano in half a second and not in ten, and costs 110 KB of C for one word.
- An opcode is a number from a ROM, and `case` by a number tests one value after the other. So a list of 32 tags turns the number into one, `OPS op nth {'add (...) 'sub (...)} case`, and the 32 bodies become a jump table.

### how a program is compiled

- `NOTE:` `compiler.slap` starts from the checker's plan, which says for each word its types, the piles that it opens and when they are given back. Alternative: a compiler of its own from the tree. It would find out again what the checker proved, and could get it wrong.
- `NOTE:` Nothing in a compiled program says what type a value has, and most values are never in memory: a list is two temporaries of QBE's, and a record one for each of its words. So names, `dup`, `swap` and `.x` are no code. Alternative: a frame in memory, as the machine of `slap.c` has it. Each word then loads and stores what it works on.
- `NOTE:` Slots and large records lie in the frame, and a word takes them by address and gives them back in place. Alternative: a copy for each call. The state of a large program is one record, so each call would copy all of it.
- `NOTE:` The run time of a compiled program is `slap.c` with `-DSLAP_PROGRAM`, without its checker and its machine. So files, sockets, the window, `show` and each error are the same code. Alternative: a run time in QBE's language over libc. Each system has its own structs, and TLS and the window would be there twice.
- `NOTE:` QBE is the only target. Alternative: a layer between the plan and the target, for LLVM or machine code. It would have to fit targets that nothing uses yet.
- qbe 1.3 stores half of a 64-bit value that it moves to a place past 32 KB of a frame, on a Mac. `mend.awk` mends that in the assembler's text.

### how `slap.c` works

`slap.c` reads the text into a tree, and walks that twice. The first walk infers each word's general type, and knows only the shapes of values. The second writes every word out at its call with concrete types, and knows which pile each value and each ref belongs to, so sizes, stacks and releases are all fixed before the program runs. What it leaves becomes code for a machine whose instructions read their values from any place of a frame: a name or a number is not copied to the stack unless something needs it there. Each instruction jumps to the next. A value is 8-byte words with no tag, except that bytes are packed in a list, a pile or a stack, and every element is in a pack. A record lies with its fields sorted by name, however the program writes them. Comments at each part of the file say the rest.
