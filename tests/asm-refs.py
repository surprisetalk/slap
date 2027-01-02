#!/usr/bin/env python3
"""examples/lib/arm64.slap, riscv.slap, x86.slap and llvm.slap against LLVM. For each machine a program in slap makes random
instructions, writes their text, and encodes them. llvm-mc must make the same bytes of the text, and refuse each instruction that
the library refuses. Every mnemonic of examples/<machine>-run.slap must come up. Then clang builds functions from the text, and
their answers must be right. The modules of llvm.slap go through opt's verifier, and what clang builds of them runs.

One in eight of the instructions is a label, and some are refused: 30000 leave 20000 to compare.

python3 tests/asm-refs.py [instructions] [seed]"""

import os, re, subprocess, sys, tempfile
from concurrent.futures import ThreadPoolExecutor

os.chdir(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
LLVM = "/opt/homebrew/opt/llvm/bin/"

# A word that draws takes a seed and leaves the next one under what it drew. `low high near` draws an int of a range, and one time
# in four an end of it or one past that. `i label-near` is a label about where item i is: every eighth item is one
COMMON = r"""
'terminal platform
args 0 nth str-float (fail) else ftoi =COUNT  args 1 nth str-float (fail) else ftoi =SEED
'draw (=xs xs len random xs swap nth) def
'near [int int int] [int int]
  (=high =low 16 random =k {(k 0 eq) (low) (k 1 eq) (high) (k 2 eq) (low dec) (k 3 eq) (high inc)
    (high low sub inc random low add)} if) effect def
'coin [int] [int bool]
  (2 random 0 eq) effect def
-- ints of all lengths, as a compiler meets them
'any-int [int] [int int]
  (2147483648 random =a 2147483648 random =b 2147483648 random =c 64 random =cut
   a 33 shl b 2 shl bxor c bxor cut shr =n  4 random =k {(k 0 eq) (n neg) (k 1 eq) (n neg dec) (n)} if) effect def
'label-near [int int] [int int]
  (=i coin (3) (100) if =most  most 2 mul inc random most sub i 8 div add 0 COUNT 8 div dec clamp) effect def
'hex [str] [str]
  (=code pile (code (btoi =n [4 0] (n swap shr 15 band =d d d 10 lt (48) (87) if add itob push) each) each) build) effect def
-- The program is all that has bytes. (plain) makes an instruction, `i (jump)` one that goes to a label, (encoded) says whether
-- the library gives bytes for a plain one, and (line) its text. (finish) writes the text and the bytes of the whole. names is the text
-- of each way to name something outside, for the linker
'make
  (=finish =line =encoded =jump =plain =names
   SEED {'keep pile 'refused pile} (COUNT (=i swap
     {(i 8 mod 0 eq) (true i 8 div #label) (i 8 mod 4 eq) (i jump apply =x true x) (plain apply =x x encoded apply x)} if
     =x =fine swap fine ((x push) 'keep edit) (x line apply =text (text push) 'refused edit) if) for) build =made drop
   made .keep finish apply =bytes =text
   text out "====\n" out bytes hex say "====" say names out "====" say made .refused (say) each) def
"""

# each machine: how llvm-mc takes it, where its code lies in an object file, and a program that makes instructions
MACHINES = {}
MACHINES["arm64"] = ["-triple=arm64-apple-macos"], "__TEXT,__text", r"""
"./examples/lib/arm64.slap" import
'reg [int] [int a64-reg]
  (40 random =n {(n 30 le) (n #x) (n 31 eq) (32 #x) (n 36 le) ({} #zr) ({} #sp)} if) effect def
'sure-reg [int] [int a64-reg]
  (32 random =n n 31 eq ({} #zr) (n #x) if) effect def
'base [int] [int a64-reg]
  (reg =r r {'zr (drop {} #sp) '_ (r)} case) effect def
'v [int] [int a64-v]
  (100 random =n n 96 lt (n 32 mod) (n 64 sub) if #v) effect def
'size [int] [int a64-size]
  ([{} #w {} #x] draw) effect def
'float [int] [int a64-float]
  ([{} #s {} #d] draw) effect def
'wide [int] [int a64-wide]
  ([{} #s {} #d {} #q] draw) effect def
'cond [int] [int a64-cond]
  ([{} #eq {} #ne {} #cs {} #cc {} #mi {} #pl {} #vs {} #vc {} #hi {} #ls {} #ge {} #lt {} #gt {} #le] draw) effect def
'mask [int a64-size] [int int]
  (=is 6 random inc 1 swap shl =span  span dec random inc =ones  span random =turn  1 ones shl dec =run
   run turn shl turn 0 eq (0) (run span turn sub shr) if bor =part
   span 64 eq (part) (0 64 span quot (span mul part 1 span shl dec band swap shl bor) for) if =whole
   is {'w (drop whole 4294967295 band) 'x (drop whole)} case =n
   6 random 0 eq (any-int) (n) if) effect def
'amount [int a64-size] [int int]
  (=is 0 is {'w (drop 31) 'x (drop 63)} case near) effect def
'operand [int a64-size] [int a64-operand]
  (=is 4 random {0 (coin (0 4095 near) (1 4095 near 4096 mul) if #imm) 1 (reg #reg)
    2 (reg =r [{} #lsl {} #lsr {} #asr] draw =by is amount =n {'reg r 'by by 'n n} #shift)
    '_ (reg =r [{} #uxtb {} #uxth {} #uxtw {} #uxtx {} #sxtb {} #sxth {} #sxtw {} #sxtx] draw =by 0 4 near =n
      {'reg r 'by by 'n n} #extend)} case) effect def
'shift [int] [int a64-shift]
  ([{} #lsl {} #lsr {} #asr {} #ror] draw) effect def
'mask-operand [int a64-size] [int a64-mask-operand]
  (=is 4 random {0 (is mask #imm) 1 (reg #reg) 2 (reg =r shift =by is amount =n {'reg r 'by by 'n n} #shift)
    '_ (reg =r shift =by is amount =n {'reg r 'by by 'n n} #not)} case) effect def
'near-mem [int int] [int a64-near]
  (=bytes base =b coin (-64 63 near bytes mul) (-64 63 near bytes mul 3 random add dec) if =n {'base b 'n n} =m
   3 random {0 (m #at) 1 (m #pre) '_ (m #post)} case) effect def
'mem [int int] [int a64-mem]
  (=bytes base =b -256 255 near =n {'base b 'n n} =m
   6 random {0 (m #at) 1 (m #pre) 2 (m #post) 3 (0 4095 near bytes mul =far {'base b 'n far} #at)
     '_ (reg =r [{} #lsl {} #uxtw {} #sxtw {} #sxtx] draw =by coin =scaled
       {'base b 'reg r 'by by 'scaled scaled} #index)} case) effect def
'plain [int] [int a64]
  (reg =to reg =a reg =b reg =c v =fto v =fa v =fb v =fc size =is float =fis cond =when-so
   29 random {
    0 ({'is is 'to to 'a a} #mov)
    1 ([{} #add {} #adds {} #sub {} #subs] draw =op is operand =y {'op op 'is is 'to to 'a a 'b y} #math)
    2 ([{} #add {} #adds {} #sub {} #subs] draw =op is operand =y {'op op 'is is 'to to 'a a 'b y} #math)
    3 ([{} #and {} #orr {} #eor {} #ands] draw =op is mask-operand =y {'op op 'is is 'to to 'a a 'b y} #logic)
    4 ([{} #and {} #orr {} #eor {} #ands] draw =op is mask-operand =y {'op op 'is is 'to to 'a a 'b y} #logic)
    5 ([{} #mul {} #mneg {} #udiv {} #sdiv {} #lsl {} #lsr {} #asr {} #ror] draw =op
      {'op op 'is is 'to to 'a a 'b b} #two)
    6 ([{} #smull {} #umull {} #smulh {} #umulh] draw =op {'op op 'to to 'a a 'b b} #long)
    7 ([{} #madd {} #msub] draw =op {'op op 'is is 'to to 'a a 'b b 'c c} #three)
    8 ([{} #rbit {} #rev16 {} #rev {} #clz {} #cls] draw =op {'op op 'is is 'to to 'a a} #one)
    9 (shift =op is amount =n {'op op 'is is 'to to 'a a 'n n} #shift)
    10 ([is #sxtb is #sxth {} #sxtw {} #uxtb {} #uxth] draw =op {'op op 'to to 'a a} #extend)
    11 ([{} #movz {} #movn {} #movk] draw =op 0 65535 near =n [0 16 32 48 8 64] draw =m
      {'op op 'is is 'to to 'n n 'at m} #wide)
    12 ([{} #csel {} #csinc {} #csinv {} #csneg] draw =op {'op op 'is is 'to to 'a a 'b b 'if when-so} #select)
    13 ({'is is 'to to 'if when-so} #set)
    14 (8 random {0 (1 {} #ldrb) 1 (2 {} #ldrh) 2 (4 {} #w #ldr) 3 (8 {} #x #ldr) 4 (1 is #ldrsb) 5 (2 is #ldrsh)
      '_ (4 {} #ldrsw)} case =op =bytes bytes mem =m {'op op 'reg to 'at m} #access)
    15 (4 random {0 (1 {} #strb) 1 (2 {} #strh) 2 (4 {} #w #str) '_ (8 {} #x #str)} case =op =bytes
      bytes mem =m {'op op 'reg to 'at m} #access)
    16 ([{} #ldp {} #stp] draw =op is {'w (drop 4) 'x (drop 8)} case near-mem =m {'op op 'is is 'a a 'b b 'at m} #pair)
    17 ([{} #ldr {} #str] draw =op wide =w w {'s (drop 4) 'd (drop 8) 'q (drop 16)} case mem =m
      {'op op 'is w 'reg fto 'at m} #float-access)
    18 ([{} #ldp {} #stp] draw =op wide =w w {'s (drop 4) 'd (drop 8) 'q (drop 16)} case near-mem =m
      {'op op 'is w 'a fa 'b fb 'at m} #float-pair)
    19 ([{} #fmul {} #fdiv {} #fadd {} #fsub {} #fmax {} #fmin {} #fmaxnm {} #fminnm {} #fnmul] draw =op
      {'op op 'is fis 'to fto 'a fa 'b fb} #float-two)
    20 ([{} #fmov {} #fabs {} #fneg {} #fsqrt {} #frintn {} #frintp {} #frintm {} #frintz {} #frinta] draw =op
      {'op op 'is fis 'to fto 'a fa} #float-one)
    21 ([{} #fmadd {} #fmsub {} #fnmadd {} #fnmsub] draw =op {'op op 'is fis 'to fto 'a fa 'b fb 'c fc} #float-three)
    22 ([{} #fcmp {} #fcmpe] draw =op coin ({} #zero) (v {'v (#v)} case) if =y {'op op 'is fis 'a fa 'b y} #float-compare)
    23 ({'is fis 'to fto 'a fa 'b fb 'if when-so} #float-select) 24 ({'is fis 'to fto 'a fa} #float-size)
    25 (coin ({'is is 'to to 'a fa} #float-bits) ({'is is 'to fto 'a a} #bits-float) if)
    26 ([{} #fcvtzs {} #fcvtzu] draw =op {'op op 'is is 'of fis 'to to 'a fa} #float-int)
    27 ([{} #scvtf {} #ucvtf] draw =op {'op op 'is fis 'of is 'to fto 'a a} #int-float)
    '_ (6 random {0 (a #jump-reg) 1 (a #call-reg) 2 ({} #ret) 3 (0 65535 near #brk) 4 (0 65535 near #svc)
      '_ (0 127 near #hint)} case)} case) effect def
'jump [int int] [int a64]
  (label-near =to sure-reg =a size =is cond =when-so 0 63 near 0 63 clamp =n
   8 random {0 (to #label #jump) 1 (to #label #call) 2 ({'if when-so 'to to} #jump-if) 3 ({'if when-so 'to to} #jump-if)
     4 ({'op {} #cbz 'is is 'a a 'to to} #jump-zero) 5 ({'op {} #cbnz 'is is 'a a 'to to} #jump-zero)
     6 (coin ({} #tbz) ({} #tbnz) if =op {'op op 'a a 'bit n 'to to} #jump-bit) '_ ({'to a 'of to} #adr)} case) effect def
[{'to 0 #x 'of "_x" 'by 8 #near} #name {'to 1 #x 'of "_y" 'by {} #got} #name {'to 2 #x 'of "_z" 'by {} #thread} #name
 "_f" #name #call "_g" #name #jump] list a64-text
(plain) (jump) (=x [x] list a64-bytes {'ok (drop true) 'no (drop false)} case) (a64-line)
(=code code a64-text code a64-bytes (fail) else) make
"""
MACHINES["riscv"] = ["-triple=riscv64-linux-gnu", "-mattr=+m,+f,+d"], ".text", r"""
"./examples/lib/riscv.slap" import
'number [int] [int int]
  (200 random =n {(n 192 lt) (n 32 mod) (n 196 lt) (32) (-1)} if) effect def
'reg [int] [int rv-reg]
  (number #x) effect def
'sure-reg [int] [int rv-reg]
  (32 random #x) effect def
'v [int] [int rv-f]
  (number #f) effect def
'float [int] [int rv-float]
  ([{} #s {} #d] draw) effect def
'kind [int] [int rv-int-kind]
  ([{} #w {} #wu {} #l {} #lu] draw) effect def
'plain [int] [int rv]
  (reg =to reg =a reg =b v =fto v =fa v =fb v =fc float =is kind =k -2048 2047 near =n
   18 random {
    0 ([{} #add {} #sub {} #sll {} #slt {} #sltu {} #xor {} #srl {} #sra {} #or {} #and {} #addw {} #subw {} #sllw {} #srlw
      {} #sraw] draw =op {'op op 'to to 'a a 'b b} #two)
    1 ([{} #mul {} #mulh {} #mulhsu {} #mulhu {} #div {} #divu {} #rem {} #remu {} #mulw {} #divw {} #divuw {} #remw {} #remuw]
      draw =op {'op op 'to to 'a a 'b b} #two)
    2 ([{} #addi {} #slti {} #sltiu {} #xori {} #ori {} #andi {} #addiw] draw =op {'op op 'to to 'a a 'n n} #with)
    3 ([{} #slli {} #srli {} #srai] draw =op 0 63 near =by {'op op 'to to 'a a 'n by} #shift)
    4 ([{} #slliw {} #srliw {} #sraiw] draw =op 0 31 near =by {'op op 'to to 'a a 'n by} #shift)
    5 (0 1048575 near =top {'to to 'n top} #lui)
    6 ([{} #lb {} #lh {} #lw {} #ld {} #lbu {} #lhu {} #lwu] draw =op {'op op 'to to 'base a 'n n} #load)
    7 ([{} #sb {} #sh {} #sw {} #sd] draw =op {'op op 'from to 'base a 'n n} #store)
    8 ([{} #flw {} #fld] draw =op {'op op 'to fto 'base a 'n n} #float-load)
    9 ([{} #fsw {} #fsd] draw =op {'op op 'from fto 'base a 'n n} #float-store)
    10 ([{} #fadd {} #fsub {} #fmul {} #fdiv {} #fsgnj {} #fsgnjn {} #fsgnjx {} #fmin {} #fmax] draw =op
      {'op op 'is is 'to fto 'a fa 'b fb} #float-two)
    11 ([{} #fmadd {} #fmsub {} #fnmsub {} #fnmadd] draw =op {'op op 'is is 'to fto 'a fa 'b fb 'c fc} #float-three)
    12 (coin ({'is is 'to fto 'a fa} #float-sqrt) ({'is is 'to fto 'a fa} #float-size) if)
    13 ([{} #feq {} #flt {} #fle] draw =op {'op op 'is is 'to to 'a fa 'b fb} #float-compare)
    14 ({'is k 'of is 'to to 'a fa} #float-int) 15 ({'is is 'of k 'to fto 'a a} #int-float)
    16 (coin ({'is is 'to to 'a fa} #float-bits) ({'is is 'to fto 'a a} #bits-float) if)
    '_ (4 random {0 ({} #ecall) 1 ({} #ebreak) '_ ({'to to 'base a 'n n} #jalr)} case)} case) effect def
'jump [int int] [int rv]
  (label-near =to sure-reg =a sure-reg =b
   5 random {0 (to #label #jump) 1 (to #label #call) 2 ({'to a 'of to} #adr)
     '_ ([{} #beq {} #bne {} #blt {} #bge {} #bltu {} #bgeu] draw =op {'op op 'a a 'b b 'to to} #branch)} case) effect def
[{'to 5 #x 'of "x" 'by 8 #near} #name {'to 6 #x 'of "y" 'by {} #got} #name {'to 7 #x 'of "z" 'by 8 #thread} #name
 "f" #name #call "g" #name #jump] list rv-text
(plain) (jump) (=x [x] list rv-bytes {'ok (drop true) 'no (drop false)} case) (rv-line)
(=code code rv-text code rv-bytes (fail) else) make
"""
MACHINES["x86"] = ["-triple=x86_64-linux-gnu"], ".text", r"""
"./examples/lib/x86.slap" import
'number [int] [int int]
  (200 random =n {(n 192 lt) (n 16 mod) (n 196 lt) (32) (-1)} if) effect def
'reg [int] [int x86-reg]
  (number #r) effect def
'xmm [int] [int x86-xmm]
  (number #xmm) effect def
'size [int] [int x86-size]
  ([{} #b {} #w {} #l {} #q] draw) effect def
'long [int] [int x86-long]
  ([{} #l {} #q] draw) effect def
'float [int] [int x86-float]
  ([{} #s {} #d] draw) effect def
'cond [int] [int x86-cond]
  ([{} #o {} #no {} #b {} #ae {} #e {} #ne {} #be {} #a {} #s {} #ns {} #p {} #np {} #l {} #ge {} #le {} #g] draw) effect def
'offset [int] [int int]
  (4 random {0 (0) 1 (-128 127 near) 2 (-2147483648 2147483647 near) '_ (-1000 1000 near)} case) effect def
'times [int] [int int]
  ([1 2 4 8 1 2 4 8 1 2 4 8 1 2 4 8 3 0] draw) effect def
'mem [int] [int x86-mem]
  (reg =b reg =i offset =n times =t
   8 random {0 ({'base b 'by i 'times t 'n n} #index) 1 ({'base b 'by i 'times t 'n n} #index)
     2 ({'by i 'times t 'n n} #scaled) 3 ({'base 5 #r 'n n} #at) 4 ({'base 4 #r 'n n} #at) '_ ({'base b 'n n} #at)} case)
   effect def
'place [int] [int x86-place]
  (coin (reg {'r (#r)} case) (mem #mem) if) effect def
'float-place [int] [int x86-float-place]
  (coin (xmm {'xmm (#xmm)} case) (mem #mem) if) effect def
'imm [int x86-size] [int int]
  (=is 4 random {0 (-128 127 near) 1 (-1000 1000 near)
    '_ (is {'b (drop -128 255) 'w (drop -32768 65535) 'l (drop -2147483648 4294967295) 'q (drop -2147483648 2147483647)}
      case near)} case) effect def
'given [int x86-size] [int x86-given]
  (=is coin (is imm #imm) (reg {'r (#r)} case) if) effect def
'math-op [int] [int x86-math]
  ([{} #add {} #or {} #and {} #sub {} #xor {} #cmp] draw) effect def
'move-op [int] [int x86-float-move]
  ([{} #movss {} #movsd {} #movaps] draw) effect def
'plain [int] [int x86]
  (reg =to reg =a place =at-it mem =m size =is long =ls float =f xmm =fto xmm =fa float-place =fp cond =so
   (a {'r (#r)} case) =from-a
   31 random {
    0 (is {'q (drop any-int) '_ (is imm)} case =n {'is is 'to to 'from n #imm} #mov)
    1 ({'is is 'to to 'from from-a} #mov) 2 ({'is is 'to to 'from m #mem} #mov)
    3 (is given =g {'is is 'to m 'from g} #store)
    4 ([ls #movzb ls #movzw ls #movsb ls #movsw {} #movsl] draw =op {'op op 'to to 'from at-it} #extend)
    5 (math-op =op {'op op 'is is 'to to 'from from-a} #math) 6 (math-op =op {'op op 'is is 'to to 'from m #mem} #math)
    7 (math-op =op is imm =n {'op op 'is is 'to to 'from n #imm} #math)
    8 (math-op =op is imm =n {'op op 'is is 'to 0 #r 'from n #imm} #math)
    9 (math-op =op is given =g {'op op 'is is 'to m 'from g} #math-at)
    10 (is given =g {'is is 'to to 'from g} #test) 11 (is given =g {'is is 'to 0 #r 'from g} #test)
    12 ([{} #not {} #neg {} #mul {} #imul {} #div {} #idiv {} #inc {} #dec] draw =op {'op op 'is is 'to at-it} #one)
    13 ({'is ls 'to to 'from at-it} #imul)
    14 (ls {'l (drop {} #l) 'q (drop {} #q)} case imm =n {'is ls 'to to 'from at-it 'n n} #imul-by)
    15 ([{} #rol {} #ror {} #shl {} #shr {} #sar] draw =op 1 is {'q (drop 63) '_ (31)} case near =n
      coin ({} #cl) (n #imm) if =by {'op op 'is is 'to at-it 'by by} #shift)
    16 ({'is ls 'to to 'from m} #lea)
    17 (4 random {0 ({'is ls 'to 0 #r 'from a} #xchg) 1 ({'is ls 'to to 'from 0 #r} #xchg) 2 ({'is ls 'to 0 #r 'from 0 #r} #xchg)
      '_ ({'is ls 'to to 'from a} #xchg)} case)
    18 ({'if so 'is ls 'to to 'from at-it} #cmov) 19 ({'if so 'to to} #set) 20 (coin (to #push) (to #pop) if)
    21 (move-op =op {'op op 'to fto 'from fp} #float-mov) 22 (move-op =op {'op op 'to m 'from fa} #float-store)
    23 ([{} #sqrt {} #add {} #mul {} #sub {} #min {} #div {} #max] draw =op {'op op 'is f 'to fto 'from fp} #float-two)
    24 ([{} #and {} #andn {} #or {} #xor] draw =op {'op op 'is f 'to fto 'from fp} #float-logic)
    25 ([{} #ucomi {} #comi] draw =op {'op op 'is f 'to fto 'from fp} #float-compare) 26 ({'is f 'to fto 'from fp} #float-size)
    27 (coin ({'is ls 'of f 'to to 'from fp} #float-int) ({'is f 'of ls 'to fto 'from at-it} #int-float) if)
    28 (coin ({'is ls 'to to 'from fa} #float-bits) ({'is ls 'to fto 'from a} #bits-float) if)
    29 (coin (at-it #jump-at) (at-it #call-at) if)
    '_ ([{} #cltd {} #cqto {} #ret {} #leave {} #ud2 {} #int3 {} #syscall {} #endbr64] draw)} case) effect def
'jump [int int] [int x86]
  (label-near =to cond =so 16 random #r =r
   10 random {0 (to #label #call) 1 (to #label #jump) 2 (to #label #jump) 3 ({'is {} #q 'to r 'from to #label} #lea)
     4 (8 random {0 ({} #b) 1 ({} #w) 2 ({} #l) '_ ({} #q)} case =is {'op {} #cmp 'is is 'to to #label 'from 5 #imm} #math-at)
     5 ({'is {} #d 'to 3 #xmm 'from to #label #mem} #float-size)
     6 ({'is {} #l 'to r 'from to #label #mem 'n 1000} #imul-by) '_ ({'if so 'to to} #jump-if)} case) effect def
[{'to 0 #r 'of "x" 'by 8 #near} #name {'to 1 #r 'of "y" 'by {} #got} #name {'to 2 #r 'of "z" 'by 8 #thread} #name
 {'op {} #add 'is {} #l 'to {'of "x" 'n -8} #name 'from 1 #imm} #math-at "f" #name #call "g" #name #jump] list x86-text
(plain) (jump) (=x [x] list x86-bytes {'ok (drop true) 'no (drop false)} case) (x86-line)
(=code code x86-text code x86-bytes (fail) else) make
"""

# what the linker is asked for, in the order of the code
LINKED = {
    "arm64": "ADDEND 0x8, PAGE21 _x, ADDEND 0x8, PAGEOFF12 _x, GOT_LOAD_PAGE21 _y, GOT_LOAD_PAGEOFF12 _y, TLVP_LOAD_PAGE21 _z, TLVP_LOAD_PAGEOFF12 _z, BRANCH26 _f, BRANCH26 _g",
    "riscv": "PCREL_HI20 x+0x8, PCREL_LO12_I .Lpcrel_hi0, GOT_HI20 y, PCREL_LO12_I .Lpcrel_hi1, TPREL_HI20 z+0x8, TPREL_ADD z+0x8, TPREL_LO12_I z+0x8, CALL_PLT f, CALL_PLT g",
    "x86": "PC32 x+0x4, REX_GOTPCRELX y-0x4, TPOFF32 z+0x8, PC32 x-0xd, PLT32 f-0x4, PLT32 g-0x4",
}

# Functions of 64 instructions each for LLVM. An instruction works on the parameters, one of each of KINDS, and on constants
LLVM_RANDOM = r"""
"./examples/lib/llvm.slap" import
[8 #int 16 #int 32 #int 64 #int 128 #int 1 #int {} #float {} #double {} #ptr] list =KINDS  6 =FLOAT  8 =PTR
-- a value of the type at this place among KINDS
'value-of [int int] [int ll-value]
  (=kind coin (kind #temp) (8 random =odd any-int =n
     {(odd 0 eq) ({} #undef) (kind 5 eq) (n 1 band #int) (kind 5 lt) (8 kind shl 64 min =bits n 64 bits sub shr #int)
      (kind 6 eq) (n bits-float #single) (kind 7 eq) (n bits-float #double) ({} #null)} if) if) effect def
'align-of [int] [int int]
  ([0 1 2 4 8 16] draw) effect def
'plain [int int] [int ll-code]
  (=to 5 random =k KINDS k nth =is  k value-of =a k value-of =b  2 random FLOAT add =fk KINDS fk nth =fis
   fk value-of =fa fk value-of =fb  PTR value-of =p  5 value-of =test  KINDS len random =any-k KINDS any-k nth =sort-k  any-k value-of =x
   16 random {
    0 ([{} #add {} #sub {} #mul {} #shl] draw =op coin ([{} #nuw {} #nsw] list) ([] list) if =flags
      {'to to 'op op 'flags flags 'is is 'a a 'b b} #two)
    1 ([{} #udiv {} #sdiv {} #lshr {} #ashr] draw =op coin ([{} #exact] list) ([] list) if =flags
      {'to to 'op op 'flags flags 'is is 'a a 'b b} #two)
    2 ([{} #urem {} #srem {} #and {} #or {} #xor] draw =op {'to to 'op op 'flags [] list 'is is 'a a 'b b} #two)
    3 ([{} #fadd {} #fsub {} #fmul {} #fdiv {} #frem] draw =op
      [{} #fast {} #nnan {} #ninf {} #nsz {} #arcp {} #contract {} #afn {} #reassoc] draw =flag
      coin ([flag] list) ([] list) if =flags {'to to 'op op 'flags flags 'is fis 'a fa 'b fb} #float-two)
    4 ({'to to 'is fis 'a fa} #fneg)
    5 ([{} #eq {} #ne {} #ugt {} #uge {} #ult {} #ule {} #sgt {} #sge {} #slt {} #sle] draw =op
      {'to to 'op op 'of is 'a a 'b b} #compare)
    6 ([{} #oeq {} #ogt {} #oge {} #olt {} #ole {} #one {} #ord {} #ueq {} #ugt {} #uge {} #ult {} #ule {} #une {} #uno] draw =op
      {'to to 'op op 'of fis 'a fa 'b fb} #float-compare)
    7 (coin ({'to to 'op {} #trunc 'of is 'a a 'is 1 #int} #convert) ([{} #zext {} #sext] draw =op
      {'to to 'op op 'of is 'a a 'is 256 #int} #convert) if)
    8 ([{} #fptoui {} #fptosi] draw =op {'to to 'op op 'of fis 'a fa 'is is} #convert)
    9 ([{} #uitofp {} #sitofp] draw =op {'to to 'op op 'of is 'a a 'is fis} #convert)
    10 (4 random {0 ({'to to 'op {} #ptrtoint 'of {} #ptr 'a p 'is is} #convert) 1 ({'to to 'op {} #inttoptr 'of is 'a a 'is {} #ptr} #convert)
      2 (7 value-of =d {'to to 'op {} #fptrunc 'of {} #double 'a d 'is {} #float} #convert)
      '_ (6 value-of =s {'to to 'op {} #fpext 'of {} #float 'a s 'is {} #double} #convert)} case)
    11 (any-k value-of =y {'to to 'test test 'is sort-k 'a x 'b y} #select)
    12 (align-of =align {'to to 'is sort-k 'at p 'align align} #load)
    13 (align-of =align {'is sort-k 'value x 'at p 'align align} #store)
    14 (coin =inside 0 7 near =n {'to to 'of {'n 8 'of 64 #int} #array 'inbounds inside 'at p 'by [{'is is 'value a} {'is 32 #int 'value n #int}] list}
      #element)
    '_ (3 value-of =n {'to to 'op {} #bitcast 'of 64 #int 'a n 'is {} #double} #convert)} case) effect def
-- so many instructions, after the seed
'body-of [int int] [int ll-code list]
  (=n {'seed 0 'code pile} ((0 #label push) 'code edit swap 'seed set
     n (9 add =to 'seed of to plain =x 'seed set (x push) 'code edit) for ({} #return push) 'code edit) build =made
   made .seed made .code) effect def
pile ("arm64-apple-macosx11.0.0" #triple push SEED COUNT 64 div (=f 64 body-of =body =seed
   {'name "f" f int-str cat 'link {} #external 'gives {} #void 'takes KINDS 'open false 'body body} #function push seed) for drop)
  build ll-text out
"""

# What LLVM takes and the library refuses, on purpose: a pattern of the text, and, where that has a number, the ends of what the
# library takes. It is counted, and never skipped in silence
LLVM_ALONE = {"arm64": [
    (r"mov \w+, [wx]32$", None, "a register that there is none of is the name of a symbol, whose address is moved"),
    (r"(?:add|sub)s? .*, #(-1)$", (0, 4095), "a number below 0 makes an add of a sub"),
    (r"ldp (?P<r>\w+), (?P=r), .*(!|\], #.*)$", None, "one register twice, which the manual leaves open once the base moves too"),
], "riscv": [], "x86": [
    (r"(?:rol|ror|shl|shr|sar)[bwl] \$(-?\d+), ", (0, 31), "a shift past the register, of which the machine takes the low 5 bits"),
    (r"(?:rol|ror|shl|shr|sar)q \$(-?\d+), ", (0, 63), "the same with 6 bits"),
    (r"\w+b \$(-?\d+), ", (-128, 255), "a number of more than 8 bits loses its high ones"),
    (r"\w+w \$(-?\d+), ", (-32768, 65535), "and one of more than 16"),
    (r"\w+l \$(-?\d+), ", (-(2**31), 2**32 - 1), "and one of more than 32"),
]}


def known(name, text):
    """whether LLVM_ALONE says why only the library refuses this"""
    found = [(m, ends) for pattern, ends, _ in LLVM_ALONE[name] if (m := re.match(pattern, text))]
    return any(not ends or not ends[0] <= int(m[1]) <= ends[1] for m, ends in found)


# functions of arm64.slap's text, and C that calls them. c0 and on give ints that a64-int made
ARM64_CALLS = r"""
"./examples/lib/arm64.slap" import
'function (=name ["\t.globl _" name "\n\t.p2align 2\n_" name ":\n"] "" join out a64-text out) def
-- long sum(const long *p, long n)
[{'is {} #x 'to 2 #x 'a {} #zr} #mov 2 #label #jump 1 #label
  {'op {} #x #ldr 'reg 3 #x 'at {'base 0 #x 'n 8} #post} #access
  {'op {} #add 'is {} #x 'to 2 #x 'a 2 #x 'b 3 #x #reg} #math {'op {} #sub 'is {} #x 'to 1 #x 'a 1 #x 'b 1 #imm} #math
  2 #label {'op {} #cbnz 'is {} #x 'a 1 #x 'to 1} #jump-zero {'is {} #x 'to 0 #x 'a 2 #x} #mov {} #ret] list "sum" function
-- double mix(double a, float b, long c): -(a * b + c), through a frame, and sum's own result of the 2 in memory
[{'op {} #stp 'is {} #x 'a 29 #x 'b 30 #x 'at {'base {} #sp 'n -32} #pre} #pair {'is {} #x 'to 29 #x 'a {} #sp} #mov
  {'is {} #d 'to 1 #v 'a 1 #v} #float-size {'op {} #scvtf 'is {} #d 'of {} #x 'to 2 #v 'a 0 #x} #int-float
  {'op {} #fmadd 'is {} #d 'to 0 #v 'a 0 #v 'b 1 #v 'c 2 #v} #float-three
  {'op {} #fneg 'is {} #d 'to 0 #v 'a 0 #v} #float-one
  {'op {} #str 'is {} #d 'reg 0 #v 'at {'base 29 #x 'n 16} #at} #float-access
  {'to 0 #x 'of "_two" 'by 0 #near} #name {'op {} #movz 'is {} #w 'to 1 #x 'n 2 'at 0} #wide "_sum" #name #call
  {'op {} #scvtf 'is {} #d 'of {} #x 'to 1 #v 'a 0 #x} #int-float
  {'op {} #ldr 'is {} #d 'reg 0 #v 'at {'base 29 #x 'n 16} #at} #float-access
  {'op {} #fadd 'is {} #d 'to 0 #v 'a 0 #v 'b 1 #v} #float-two
  {'op {} #ldp 'is {} #x 'a 29 #x 'b 30 #x 'at {'base {} #sp 'n 32} #post} #pair {} #ret] list "mix" function
-- long collatz(long n): how many steps lead to 1
[{'is {} #x 'to 1 #x 'a {} #zr} #mov 3 #label {'op {} #subs 'is {} #x 'to {} #zr 'a 0 #x 'b 1 #imm} #math
  {'if {} #eq 'to 5} #jump-if {'op {} #tbnz 'a 0 #x 'bit 0 'to 4} #jump-bit
  {'op {} #lsr 'is {} #x 'to 0 #x 'a 0 #x 'n 1} #shift {'op {} #add 'is {} #x 'to 1 #x 'a 1 #x 'b 1 #imm} #math 3 #label #jump
  4 #label {'op {} #add 'is {} #x 'to 0 #x 'a 0 #x 'b {'reg 0 #x 'by {} #lsl 'n 1} #shift} #math
  {'op {} #add 'is {} #x 'to 0 #x 'a 0 #x 'b 1 #imm} #math {'op {} #add 'is {} #x 'to 1 #x 'a 1 #x 'b 1 #imm} #math
  3 #label #jump 5 #label {'is {} #x 'to 0 #x 'a 1 #x} #mov {} #ret] list "collatz" function
SEED COUNT (=i any-int =n ["// " n int-str] "" join say n 0 #x a64-int [{} #ret] list cat "c" i int-str cat function) for drop
"""
ARM64_MAIN = r"""
#include <stdio.h>
long two[] = {40, 2}, sum(const long *, long), collatz(long); double mix(double, float, long); DECLARE
static int bad; static void is(const char *name, double got, double want) { if (got != want) bad = 1, printf("%s: got %g, want %g\n", name, got, want); }
int main(void) {
  long p[] = {5, -7, 1000000007}; is("sum", sum(p, 3), 1000000005); is("sum of none", sum(p, 0), 0);
  is("mix", mix(1.5, 2.5f, -3), -(1.5 * 2.5 - 3) + 42); is("collatz", collatz(27), 111);
  CHECKS
  return bad; }
"""


def arm64_calls(seed):
    """what is wrong with the functions that cc builds from a64-text"""
    if os.uname().machine != "arm64":
        return [f"arm64: expected a Mac with an arm64 to run the functions on, got {os.uname().machine}"]
    made = run(["./slap", "200", str(seed)], input=(COMMON + ARM64_CALLS).encode())
    if made.returncode:
        return [f"arm64: the program of functions stopped: {made.stderr.decode()[:2000]}"]
    wants = [int(n) for n in re.findall(r"(?m)^// (-?\d+)$", made.stdout.decode())]
    checks = " ".join(f'if (c{i}() != (long){n % 2**64}ul) bad = 1, puts("a64-int {n}");' for i, n in enumerate(wants))
    with tempfile.TemporaryDirectory() as d:
        open(d + "/f.s", "wb").write(made.stdout)
        open(d + "/main.c", "w").write(ARM64_MAIN.replace("DECLARE", " ".join(f"long c{i}(void);" for i in range(len(wants)))).replace("CHECKS", checks))
        built = run(["cc", "-o", d + "/t", d + "/main.c", d + "/f.s"])
        if built.returncode:
            return [f"arm64: cc refuses the functions:\n{built.stderr.decode()[:3000]}"]
        r = run([d + "/t"])
    print(f"arm64: {3 + len(wants)} functions built by cc ran")
    return [f"arm64: the functions exit with {r.returncode}: {r.stdout.decode()}"] if r.returncode else []


def run(cmd, **k):
    try:
        return subprocess.run(cmd, capture_output=True, timeout=300, **k)
    except FileNotFoundError:
        sys.exit(f"asm-refs: expected {cmd[0]}, found none. Fix: brew install llvm")


def machine(name, count, seed):
    """what differs, and how many instructions have bytes, are refused by both, and by the library alone for a known reason"""
    flags, section, program = MACHINES[name]
    made = run(["./slap", str(count), str(seed)], input=(COMMON + program).encode())
    if made.returncode:
        return [f"{name}: its program stopped: {made.stderr.decode()[:2000]}"], 0, 0, 0
    text, code, names, refused = made.stdout.decode().split("====\n")
    code, lines, refused = bytes.fromhex(code), [x for x in text.split("\n") if x.startswith("\t")], refused.splitlines()
    bad = []
    with tempfile.TemporaryDirectory() as d:
        r = run([LLVM + "llvm-mc", *flags, "-filetype=obj", "-o", d + "/t.o"], input=text.encode())
        if r.returncode:
            return [f"{name}: llvm-mc refuses what the library takes:\n{r.stderr.decode()[:3000]}"], 0, 0, 0
        run([LLVM + "llvm-objcopy", f"--dump-section={section}={d}/t.bin", d + "/t.o"])
        want = open(d + "/t.bin", "rb").read()
        if want != code:
            # where each instruction lies, as LLVM's own disassembler sees it
            dump = run([LLVM + "llvm-objdump", "-d", "--no-show-raw-insn", "--no-print-imm-hex", d + "/t.o"]).stdout.decode()
            at = [int(m[1], 16) for m in re.finditer(r"(?m)^\s*([0-9a-f]+):\s", dump)] + [len(want)]
            for line, a, b in zip(lines, at, at[1:]):
                if want[a:b] != code[a:b]:
                    bad.append(f"{name}: {line.strip()!r} at {a}: LLVM has {want[a:b].hex(' ')}, the library {code[a:b].hex(' ')}")
            bad = bad or [f"{name}: LLVM has {len(want)} bytes, and the library {len(code)}"]
        r = run([LLVM + "llvm-mc", *flags, "-filetype=obj", "-o", d + "/n.o"], input=names.encode())
        r = r if r.returncode else run([LLVM + "llvm-objdump", "-r", d + "/n.o"])
        asked = sorted(re.findall(r"(?m)^([0-9a-f]+) (?:R_RISCV|R_X86_64|ARM64_RELOC)_(\S+)\s+(\S+)$", r.stdout.decode()), key=lambda x: (x[0], x[1] != "ADDEND"))
        if (got := ", ".join(f"{kind} {name}" for _, kind, name in asked)) != LINKED[name]:
            bad.append(f"{name}: the names ask the linker for {got or r.stderr.decode()}, expected {LINKED[name]}")
    r = run([LLVM + "llvm-mc", *flags, "-filetype=null"], input="\n".join(refused).encode())
    errors = {int(n) for n in re.findall(r"<stdin>:(\d+):\d+: error", r.stderr.decode())}
    taken = [x for i, x in enumerate(refused, 1) if i not in errors]
    strange = [x for x in taken if not known(name, x)]
    bad += [f"{name}: the library refuses {x!r}, and LLVM takes it" for x in strange]
    table = open(f"examples/{name}-run.slap").read()
    bad += [f"{name}: no {x!r} came up" for x in sorted(mnemonics(table) - {x.split()[0] for x in lines})]
    return bad, len(lines), len(refused) - len(taken), len(taken) - len(strange)


def mnemonics(table):
    """what the texts of a table of instructions start with"""
    texts = re.findall(r'"((?:[^"\\]|\\.)*)"\s+"[0-9a-f]+" same', table)
    return {line.split()[0] for text in texts for line in text.split("; ") if not line.endswith(":")}


def llvm(count, seed):
    """what is wrong with the modules of llvm.slap"""
    tested = run(["./slap", "--run", "examples/llvm-run.slap"])
    made = run(["./slap", str(count), str(seed)], input=(COMMON + LLVM_RANDOM).encode())
    for r in tested, made:
        if r.returncode:
            return [f"llvm: its program stopped: {r.stderr.decode()[:2000]}"]
    bad = []
    with tempfile.TemporaryDirectory() as d:
        for name, text in ("t", tested.stdout), ("r", made.stdout):
            open(f"{d}/{name}.ll", "wb").write(text)
            r = run([LLVM + "opt", "-passes=verify", "-disable-output", f"{d}/{name}.ll"])
            bad += [f"llvm: opt refuses {name}.ll:\n{r.stderr.decode()[:3000]}"] if r.returncode else []
        for level in "-O0", "-O2":
            r = run([LLVM + "clang", level, "-Wno-override-module", "-o", d + "/t", d + "/t.ll"])
            r = r if r.returncode else run([d + "/t"])
            if (r.returncode, r.stdout) != (0, b"llvm-selftest-ok\n"):
                bad.append(f"llvm: clang {level} and its program exit with {r.returncode}: {(r.stdout + r.stderr).decode()[:3000]}")
    ops = [re.findall(r"(?m)^\t(?:%t\d+ = )?((?:[if]cmp )?\w+)", x.stdout.decode()) for x in (tested, made)]
    missing = set(ops[0]) - set(ops[1]) - set("alloca extractvalue insertvalue phi call br switch".split())  # only the tested one has these
    print(f"llvm: the module that tests itself ran, and opt's verifier took {len(ops[1])} random instructions")
    return bad + [f"llvm: no {x!r} came up" for x in sorted(missing)]


def main():
    count, seed = [int(x) for x in (sys.argv[1:] + ["30000", "1"][len(sys.argv) - 1 :])][:2]
    if count < 10000:
        sys.exit(f"asm-refs: expected 10000 instructions or more, so that each operation comes up, got {count}")
    count += -count % 8
    with ThreadPoolExecutor(3) as pool:
        results = dict(zip(MACHINES, pool.map(lambda n: machine(n, count, seed), MACHINES)))
    bad = []
    for name, (wrong, coded, both, alone) in results.items():
        bad += wrong
        print(f"{name}: {coded} instructions compared with LLVM's bytes, {both} refused by both, and {alone} by the library alone, as LLVM_ALONE says")
    bad += arm64_calls(seed) + llvm(count, seed)
    for x in bad[:40]:
        print(x)
    print(f"seed {seed}: {len(bad)} differences")
    sys.exit(bool(bad))


main()
