#!/usr/bin/env python3
"""Integration test for examples/lib/lua.slap: each tests/lua/*.lua must print
exactly what the system `lua` prints; pico8-only syntax prints what pico8
would; and each refused program dies with its message and line."""

import atexit, concurrent.futures, glob, os, re, shutil, subprocess, sys, tempfile

sys.path.insert(0, os.path.dirname(__file__))
import harness

check, count = harness.make_check("lua")
tmp = tempfile.mkdtemp(prefix="slap-lua-")
atexit.register(shutil.rmtree, tmp)
SRC = harness.source("lua-run").encode()
# Every interpreter starts at once, since each spends most of its time checking
# lua.slap, and the checks read the results in order.
POOL = concurrent.futures.ThreadPoolExecutor(os.cpu_count())


def slap(*args, cmd=harness.BIN, input=SRC):
    return POOL.submit(subprocess.run, [cmd, *args], input=input, capture_output=True, timeout=60)


def write(name, text):
    path = os.path.join(tmp, name)
    with open(path, "w") as f:
        f.write(text)
    return path


def frames(path):
    m = re.search(r"^-- frames: (\d+)$", open(path).read(), re.M)
    if not m:
        sys.exit(f"lua: {path} has no '-- frames: N' line")
    return m.group(1)


# pico8's own syntax, which the system lua cannot run.
PICO8 = [
    ("not equal", "print(1 != 2, 1 != 1)", "true\tfalse\n"),
    ("integer division", "print(7 \\ 2, -7 \\ 2)", "3\t-4\n"),
    ("xor", "print(12 ^^ 10)", "6\n"),
    ("binary and hex fractions", "print(0b101, 0x1.8, 0b1.1)", "5\t1.5\t1.5\n"),
    ("decimal fraction", "print(0.5, .25, 1.75 + 1)", "0.5\t0.25\t2.75\n"),
    ("logical shift", "print(-1 >>> 31 == 0x0.0001)", "true\n"),
    ("arithmetic shift", "print(-16 >> 2)", "-4\n"),
    (
        "rotate",
        "print(1 <<> 16 == 0x0.0001, 1 << 16, 0x0.0001 >>< 1 == 0x8000)",
        "true\t0\ttrue\n",
    ),
    ("16.16 wraps", "print(32767 + 1)", "-32768\n"),
    ("hex wraps", "print(0xffff)", "-1\n"),
    ("multiply keeps fractions", "print(1.5 * 1.5, -1.5 * 2)", "2.25\t-3\n"),
    ("divide", "print(7 / 2, 1 / 3, -1 / 4)", "3.5\t0.3333\t-0.25\n"),
    ("power", "print(2 ^ 10, 3 ^ 0)", "1024\t1\n"),
    ("double-slash comment", "print(1) // print(2)", "1\n"),
    ("long comment", "--[[ print(1)\nprint(2) ]] print(3)", "3\n"),
    ("leveled long comment", "--[==[\nprint(1)\n]] ]=]\n]==] print(2) --[=[ x ]=] print(3)", "2\n3\n"),
    ("leveled long string", "print([==[a]]b]=]c]==])", "a]]b]=]c\n"),
    ("long string folds CR LF", "print(#[[a\r\nb]], #[[a\rb]])", "3\t3\n"),
    ("string call", 'print "hi"', "hi\n"),
    ("compound assignment", "local a = 5 a += 2 a *= 3 a -= 1 a ..= '!' print(a) b = 7 b \\= 2 b ^^= 1 print(b)", "20!\n2\n"),
    ("one-line if", "local x = 3\nif (x > 2) print('big') x = 0\nif (x > 2) print('no') else print('else')\nprint(x)", "big\nelse\n0\n"),
    ("one-line while", "local n = 0\nwhile (n < 3) n += 1\nprint(n)", "3\n"),
    ("compound field assignment", "local q = {}\nq.v = 1 q.v += 4 q['v'] *= 2\nprint(q.v)", "10\n"),
    ("clip keeps writes on the screen", "clip(0, -300, 128, 10) pset(0, 200, 7) print(sget(0, 72))", "0\n"),
    ("fset takes any truthy value", "fset(0, 0, 1) print(fget(0))", "1\n"),
    ("fget past bit 7", "fset(0, 0, true) print(fget(0, 16), fget(0, 8))", "false\tfalse\n"),
    ("length past a hole", "local t = {1, 2, 3, nil, 5} print(#t) local u = {} for i = 1, 5 do u[i] = i end u[3] = nil print(#u) u[5] = nil print(#u)", "5\n5\n4\n"),
    ("chr and ord take several", "print(chr(72, 105), chr() == '', ord('abc', 1, 3))", "Hi\ttrue\t97\t98\t99\n"),
    ("tonum flags", "print(tonum('ff', 1), tonum('1234', 2), tonum('0x10'))", "255\t0\t16\n"),
    ("sub of a number", "print(sub(12345, 2, 3))", "23\n"),
    ("rotate assignment", "local x = 1 x <<>= 1 x >><= 1 print(x)", "1\n"),
    ("prelude tables", "local t = {} add(t, 1) add(t, 2) add(t, 3, 1) del(t, 2) deli(t) foreach(t, print) print(#t, count(t), mid(5, 1, 3), mid(nil, 2, 1))", "3\n1\t1\t3\t1\n"),
    ("count of a value", "print(count({1, 2, 2}, 2), count({1, nil, 3}), count({1, false}, false))", "2\t2\t1\n"),
    ("foreach deletes", "local t = {1, 2, 3, 4} foreach(t, function(v) print(v) if v == 2 then del(t, v) end end)", "1\n2\n3\n4\n"),
    ("huge sprite", "spr(0, 0, 0, 2000, 2000) sspr(0, 0, 8, 8, 0, 0, 30000, 30000) print('drawn')", "drawn\n"),
    ("division edges", "print(1 / 0 == 0x7fff.ffff, -1 / 0 == 0x8000.0001, 7 / 2, -7 / 2, tostr(-1 / 3, 1))", "true\ttrue\t3.5\t-3.5\t0xffff.aaab\n"),
    ("modulo edges", "print(5 % 0, -7 % 3, 7 % -3, -7 % -3)", "0\t2\t1\t2\n"),
    ("integer division truncates first", "print(tostr(-1 \\ 3, 1), 7 \\ 0)", "0xffff.0000\t32767\n"),
    ("shift by a negative count", "print(tostr(-1 << -1, 1), tostr(-1 >>> -1, 1))", "0x7fff.8000\t0xfffe.0000\n"),
    ("abs of -32768", "print(tostr(abs(0x8000), 1))", "0x7fff.ffff\n"),
    ("fractional power", "print(2 ^ 0.5, 2 ^ -1)", "1.4142\t0.5\n"),
    ("string arithmetic", "print('5' + 1, '0x10' * 2, 10 - '2.5', pget('1', '1'))", "6\t32\t7.5\t0\n"),
    ("map rows 32 to 63 are sprite memory", "mset(0, 32, 0x21) print(sget(0, 64), sget(1, 64)) sset(0, 65, 3) print(mget(64, 32))", "1\t2\n3\n"),
    ("flags are bytes", "fset(5, 8, true) print(fget(5))", "0\n"),
    ("coordinates wrap at int16", "camera(-17, -25) rectfill(128, 32767, 53, 114, 1) print(pget(60, 60))", "1\n"),
    ("api numbers read like lua_tonumber", "print(band(true, 3), flr('2.5'), min(nil, '7'))", "0\t2\t0\n"),
    ("numbers print as %1.4f does", "print(0x0.08, -0x0.0003, 3.03125, 0x0.0001)", "0.0312\t-0\t3.0312\t0\n"),
    ("clip inside the old clip", "clip(10, 10, 20, 20) print(clip(0, 0, 15, 15, true)) print(clip())", "10\t10\t30\t30\n10\t10\t15\t15\n"),
    ("flipped sprites", "sset(3, 0, 8) sset(3, 1, 9) spr(0, 0, 0, 1, 1, false, true) spr(0, 20, 0, 1, 1, true, true) print(pget(3, 7), pget(3, 6), pget(3, 0), pget(24, 7), pget(24, 6))", "8\t9\t0\t8\t9\n"),
    ("a negative sprite is left of the sheet", "sset(3, 0, 8) spr(-1, 0, 40, 2, 1) print(pget(3, 40), pget(11, 40))", "0\t8\n"),
    ("fset clears a flag", "fset(6, 2) fset(6, 3, true) fset(6, 1, false) print(fget(6))", "8\n"),
    ("angles", "print(sin(0.25), cos(0), cos(0.5), atan2(1, 0), atan2(0, 1), atan2(-1, 0), atan2(0, -1), atan2(-1, -1))", "-1\t1\t-1\t0\t0.75\t0.5\t0.25\t0.375\n"),
    ("square roots", "print(sqrt(2), sqrt(144), sqrt(-1))", "1.4142\t12\t0\n"),
    ("srand", "srand(0) print(tostr(rnd(), 1)) srand(7) print(tostr(rnd(), 1), flr(rnd(100)))", "0x0000.8474\n0x0000.d5de\t60\n"),
    ("a circle at the last column", "camera() circ(130, 60, 3, 8) print(pget(127, 60))", "8\n"),
    ("the map", "mset(2, 3, 5) print(mget(2, 3), mget(1, 3), mget(128, 3))", "5\t0\t0\n"),
    ("a line under a camera", "camera(10, 0) line(10, 20, 20, 20, 9) camera() print(pget(0, 20), pget(10, 20), pget(11, 20))", "9\t9\t0\n"),
    ("question print", "?1, 'two'\n? 3", "1\ttwo\n3\n"),
]
# Each program dies, exit 1, and its message names the line.
ERRORS = [
    (
        "arithmetic on nil",
        "print(1)\nprint(x + 1)",
        "lua: line 2: attempt to perform arithmetic on a nil value",
    ),
    ("call nil", "\n\nfoo()", "lua: line 3: attempt to call a nil value"),
    ("compare", 'print(1 < "a")', "lua: line 1: attempt to compare number with string"),
    (
        "concatenate",
        "print(1 .. nil)",
        "lua: line 1: attempt to concatenate a nil value",
    ),
    ("length", "print(#5)", "lua: line 1: attempt to get the length of a number value"),
    (
        "unclosed call",
        "print(1",
        "lua: line 1: expected ')' to close the arguments, found the end of the input",
    ),
    ("not a statement", "x", "lua: line 1: expected a statement, found 'x'"),
    ("not an expression", "print(+)", "lua: line 1: expected an expression, found '+'"),
    (
        "string bytes",
        "local s = 'x' for i = 1, 20 do s = s .. s end\nfor i = 1, 300 do local t = s .. i end",
        "lua: line 2: more than 268435456 bytes of strings made",
    ),
    ("unfinished string", 'print("ab\n")', "lua: line 1: unfinished string"),
    ("unknown escape", 'print("\\q")', "lua: line 1: unknown escape \\q"),
    ("malformed number", "print(3x)", "lua: line 1: malformed number"),
    (
        "long fraction",
        "print(0.1234567891)",
        "lua: line 1: a decimal fraction has more than 9 digits",
    ),
    ("unexpected character", "print(1) $", "lua: line 1: unexpected character 36"),
    (
        "unfinished long string",
        "print([[abc",
        "lua: line 1: unfinished long string or comment",
    ),
    ("backslash at the end", 'print("a\\', "lua: line 1: unfinished string"),
    ("CR counts lines", "print(1)\rprint(nil+1)", "lua: line 2: attempt to perform arithmetic"),
    ("hex point alone", "print(0x.)", "lua: line 1: expected a digit"),
    ("NUL byte", "print(1)\0print(2)", "lua: line 1: unexpected character 0"),
    ("unfinished leveled comment", "print(1) --[==[ x\n]=]", "lua: line 1: unfinished long string or comment"),
    ("bad long bracket", "print([=x)", "lua: line 1: expected [ after [= to start a long string"),
    ("break outside a loop", "break", "lua: line 1: break outside a loop"),
    ("goto", "goto x", "lua: line 1: goto and labels are not supported"),
    ("power past any number", "local x = -32768 print(x ^ 33)", "lua: line 1: ^ gives no 16.16 number for these operands"),
    ("unsupported", "print(stat(1))", "lua: line 1: pico8's 'stat' is not supported"),
    ("too many results", "local function f() return 1 end local " + ", ".join(f"a{i}" for i in range(260)) + " = f()", "lua: line 1: a call expects more than 254 results"),
    ("vararg parameter", "function f(...) end", "lua: line 1: varargs (...) are not supported"),
    ("missing end", "if x then print(1)", "lua: line 1: expected 'end' to close 'if', found the end of the input"),
    ("return not last", "return 1 print(2)", "lua: line 1: expected the end of the block after 'return', found 'print'"),
    ("assign to a call", "f() = 1", "lua: line 1: expected a name or a field to assign to, found 'f'"),
    ("parameters need commas", "function f(a b) end", "lua: line 1: expected ')' to close the parameters, found 'b'"),
    ("deep recursion", "local function f(n) return f(n + 1) end f(1)", "lua: line 1: stack overflow: more than 1000 nested calls"),
    ("for step zero", "for i = 1, 2, 0 do end", "lua: line 1: 'for' step is zero"),
    ("for start", "for i = nil, 2 do end", "lua: line 1: 'for' start must be a number"),
    ("call a number", "local x = 5\nx()", "lua: line 2: attempt to call a number value"),
    ("index nil", "local t = nil\nprint(t.x)", "lua: line 2: attempt to index a nil value"),
    ("set a nil key", "local t = {}\nt[nil] = 1", "lua: line 2: table index is nil"),
    ("pairs of nil", "for k in pairs(nil) do end", "lua: line 1: bad argument #1 to 'pairs' (table expected, got nil)"),
    ("next of a missing key", "print(next({}, 'x'))", "lua: line 1: invalid key to 'next'"),
    ("method on nil", "local o = {}\no:m()", "lua: line 2: attempt to call a nil value"),
    ("for in needs in", "for k, v do end", "lua: line 1: expected '=' or 'in' after the for's names, found 'do'"),
    ("unclosed table", "local t = {1, 2", "lua: line 1: expected ',' or '}' in the table, found the end of the input"),
    (
        "deep nesting",
        "print(" + "(" * 300 + "1" + ")" * 300 + ")",
        "lua: line 1: an expression nests deeper than 200 levels",
    ),
]
# Carts: the .p8 text format.
HEAD = "pico-8 cartridge // http://www.pico-8.com\nversion 42\n"
CARTS = [
    ("bad hex", "__lua__\n__gfx__\n" + "0g" + "0" * 126 + "\n", "lua: cart line 5: __gfx__ has a digit that is not hex"),
    ("short row", "__lua__\n__map__\n0102\n", "lua: cart line 5: a __map__ row has 4 digits, not 256"),
    ("no lua", "__gfx__\n", "lua: the cart has no __lua__ section"),
    ("cart error line", "__lua__\nx = 1\nx = x + nil\n", "lua: line 5: attempt to perform arithmetic on a nil value"),
    ("glyph", '__lua__\n-- ❎ in a comment is fine\nprint("❎")\n', "lua: line 5: a cart string holds a non-ASCII character"),
    ("glyph in a long string", "__lua__\nprint([[\nab\n❎\n]])\n", "lua: line 6: a cart string holds a non-ASCII character"),
    ("frame loop error", "__lua__\n_update = 5\n", "lua: the frame loop's line 2: attempt to call a number value"),
]
TIC_ERRORS = [
    ("pico8's +=", "local x = 1\nx += 1\nfunction TIC() end", "lua: line 4: expected a statement, found 'x'"),
    ("pico8's !=", "x = 1 != 2\nfunction TIC() end", "lua: line 3: unexpected character 33"),
    ("pico8's short if", "if (x) x = 1\nfunction TIC() end", "lua: line 3: expected 'then' after the condition, found 'x'"),
    ("int by zero", "function TIC()\n trace(1 // 0) end", "lua: line 4: attempt to divide by zero"),
    ("fraction as bits", "function TIC() trace(1.5 | 1) end", "lua: line 3: number has no integer representation"),
    ("nan as a key", "function TIC() local t = {} t[0/0] = 1 end", "lua: line 3: table index is NaN"),
    ("int against text", 'function TIC() trace(1 < "2") end', "lua: line 3: attempt to compare number with string"),
    ("bad argument", "function TIC() string.rep() end", "lua: line 3: bad argument #1 to 'rep' (string expected, got nil)"),
    ("bad pattern", 'function TIC()\n trace(("a"):gsub("[a", "")) end', "lua: line 4: malformed pattern (missing ']')"),
    ("error", 'function TIC() error("boom") end', "lua: line 3: boom"),
    ("format's end", 'function TIC() string.format("50%", 3) end', "lua: line 3: invalid option '%<\\0>' to 'format'"),
    ("deep pattern", 'function TIC()\n local s = ("ab"):rep(100) s:match("^" .. ("a?b?"):rep(100000)) end', "lua: line 4: pattern too complex"),
    ("pattern of 201 levels", 'function TIC() (("a"):rep(300)):match(("a?"):rep(200)) end', "lua: line 3: pattern too complex"),
    ("slow pattern", 'function TIC()\n (("a"):rep(1000)):find(".-.-b") end', "lua: line 4: ran more than 20000000 instructions"),
    ("slow plain find", 'function TIC()\n local s = ("a"):rep(1000000) s:find(("a"):rep(500000) .. "b", 1, true) end', "lua: line 4: ran more than 20000000 instructions"),
    ("huge circle", "function TIC() circ(0, 0, 2147483647, 1) end", "lua: line 3: ran more than 20000000 instructions"),
    ("rep without end", 'function TIC() while true do ("a"):rep(100000000) end end', "lua: line 3: ran more than 20000000 instructions"),
    ("unpack without end", "function TIC() local t = {} while true do table.unpack(t, 1, 900000) end end", "lua: line 3: ran more than 20000000 instructions"),
    ("cosh", "function TIC() math.cosh(1) end", "lua: line 3: tic80's 'math.cosh' is not supported"),
    ("string.pack", 'function TIC() ("b"):pack(1) end', "lua: line 3: tic80's 'string.pack' is not supported"),
    ("_G", "function TIC() trace(_G.x) end", "lua: line 3: tic80's '_G' is not supported"),
    ("a loop over _G", "function TIC() for k in pairs(_G) do end end", "lua: line 3: tic80's '_G' is not supported"),
    ("debug", "function TIC() debug.traceback() end", "lua: line 3: tic80's 'debug' is not supported"),
    ("gsub's count", 'function TIC() ("a"):gsub("a", "b", 1.5) end', "lua: line 3: bad argument #4 to 'gsub' (number has no integer representation)"),
    ("gmatch", "function TIC() string.gmatch() end", "lua: line 3: bad argument #1 to 'gmatch' (string expected, got nil)"),
    ("modf", 'function TIC() math.modf("x") end', "lua: line 3: bad argument #1 to 'modf' (number expected, got string)"),
    ("deg", 'function TIC() math.deg("x") end', "lua: line 3: bad argument #1 to 'deg' (number expected, got string)"),
    ("concat past the ends", 'function TIC() table.concat({1, 2, 3}, ",", math.mininteger, math.maxinteger) end', "lua: line 3: invalid value (nil) at index -9223372036854775808 in table for 'concat'"),
    ("rawget", 'function TIC() rawget("x", 1) end', "lua: line 3: bad argument #1 to 'rawget' (table expected, got string)"),
    ("sort", "function TIC() table.sort({2, 1}, false) end", "lua: line 3: bad argument #2 to 'sort' (function expected, got boolean)"),
    ("move that wraps", "function TIC() table.move({1, 2}, 1, 2, math.maxinteger) end", "lua: line 3: bad argument #4 to 'move' (destination wrap around)"),
    ("move of too much", "function TIC() table.move({1}, math.mininteger, math.maxinteger, 1) end", "lua: line 3: bad argument #3 to 'move' (too many elements to move)"),
    ("type", "function TIC() type() end", "lua: line 3: bad argument #1 to 'type' (value expected)"),
    ("tostring", "function TIC() tostring() end", "lua: line 3: bad argument #1 to 'tostring' (value expected)"),
    ("trace", "function TIC() trace() end", "lua: line 3: invalid params, trace(text,[color])"),
    ("metatables", "function TIC() setmetatable({}, {}) end", "lua: line 3: tic80's 'setmetatable' is not supported"),
    ("pcall", "function TIC() pcall(trace) end", "lua: line 3: tic80's 'pcall' is not supported"),
    ("clip", "function TIC() clip(0, 0, 9, 9) end", "tic80's 'clip' is not supported"),
    ("data row's length", "function TIC() end\n-- <TILES>\n-- 001:0123\n-- </TILES>", "lua: line 5: a row of TILES has 64 digits, not 4"),
    ("data row's number", "function TIC() end\n-- <TILES>\n-- 256:" + "0" * 64 + "\n-- </TILES>", "lua: line 5: TILES has rows 0 to 255, not 256"),
    ("data row's digits", "function TIC() end\n-- <MAP>\n-- 000:" + "g" * 480 + "\n-- </MAP>", "lua: line 5: MAP has a digit that is not hex"),
    ("data without an end", "function TIC() end\n-- <MAP>\n", "lua: line 4: -- <MAP> has no -- </MAP>"),
    ("argument count", "function TIC() rect(1, 2, 3) end", "invalid parameters, rect(x,y,w,h,color)"),
    ("peek past the palette", "function TIC() peek(0) end", "tic80's peek reads only the palette, 16320 to 16367 (0x3FC0 to 0x3FEF), not 0"),
    ("peek just past the palette", "function TIC() peek(16368) end", "tic80's peek reads only the palette, 16320 to 16367 (0x3FC0 to 0x3FEF), not 16368"),
    ("string argument", 'function TIC() rect("a", 0, 1, 1, 2) end', "tic80: argument 1 must be a number, got string"),
    ("nil argument", "function TIC() line(0, 0, 1, nil, 2) end", "tic80: argument 4 must be a number, got nil"),
    ("peek bits", "function TIC() peek(16320, 4) end", "tic80's peek reads only 8 bits, not 4"),
    ("poke bits", "function TIC() poke(16320, 1, 4) end", "tic80's poke writes only 8 bits, not 4"),
    ("no TIC", "x = 1", "attempt to call a nil value"),
]

LUA = [(path, slap(path, cmd="lua", input=None), slap(path)) for path in sorted(glob.glob("tests/lua/*.lua"))]
# The cases run as one program, each in its own block after a "#n" line, since
# each ./slap spends most of its time checking lua.slap.
PICO8_RUN = slap(write("pico8.lua", "\n".join(f"print('#{i}')\ndo\n{text}\nend" for i, (_, text, _) in enumerate(PICO8))))
ERROR_RUNS = [slap(write(name.replace(" ", "-") + ".lua", text)) for name, text, _ in ERRORS]
CART_RUNS = [slap(write(name.replace(" ", "-") + ".p8", HEAD + text), "2") for name, text, _ in CARTS]
FRAMES_RUN = slap(write("frames.p8", HEAD + "__lua__\nn = 0\nfunction _update() n = n + 1 end\nfunction _draw() pset(n, 100, 7) ?'hi' end\n"), "3")
scroll = write("scroll.p8", HEAD + "__lua__\nfunction _draw() local s = '' for i = 1, 50 do s = s .. '\\n' end print(s .. 'x') printh(sget(0, 0)) printh(print(chr(130, 97), 0, 0)) end\n__gfx__\n5" + "0" * 127 + "\n")
SCROLL_RUN = slap(scroll, "1")
# A return ends the main chunk only: the frames still run, after _init in pico8.
RETURN_RUNS = [
    slap(write("return.p8", HEAD + "__lua__\nfunction _init() x = x + 1 end function _draw() pset(0, 0, x) end\nx = 7 return 5\n"), "1"),
    slap(write("return.lua", "-- script: lua\nx = 8 function TIC() pix(0, 0, x) end return 5\n"), "1"),
]
COUNT_RUNS = [(arg, slap(scroll, arg)) for arg in ["abc", "-1", "", "123456"]]
CARTS_P8 = sorted(glob.glob("tests/pico8/*.p8"))
CARTS_TIC = sorted(set(glob.glob("tests/tic80/*.lua")) - {"tests/tic80/pads.lua"})  # run_slap.py runs that one in a window
CART_DIFFS = {path: slap(path, frames(path)) for path in CARTS_P8 + CARTS_TIC}
TIC_RUNS = [slap(write("tic-" + name.replace(" ", "-") + ".lua", "-- title: t\n-- script: lua\n" + text + "\n"), "1") for name, text, _ in TIC_ERRORS]
TIC_RAM_RUN = slap(write("tic-ram.lua", "-- script: lua\nfunction TIC() poke(16320, 7) trace(peek(16320)) trace(peek(16321)) trace(time()) trace(nil) end trace(time())\n"), "3")
# a queue that takes its first key and clears it passes over the cleared ones once. It reached the step limit at 6800 of them
TIC_QUEUE_RUN = slap(write("tic-queue.lua", """-- script: lua
function TIC()
  local open, sum = {}, 0
  for i = 1, 9000 do open[i] = i end
  while next(open) do local k = next(open) sum = sum + k open[k] = nil end
  local t, s = {a = 1, b = 2, c = 3}, ""
  t.a = nil next(t) t.a = 9
  for k, v in pairs(t) do s = s .. k .. v end
  trace(sum .. " " .. s)
end
"""), "1")
# (12, 23) lies on an edge, within TIC-80's DBL_EPSILON of it
TIC_TRI_RUN = slap(write("tic-tri.lua", "-- script: lua\nfunction TIC() tri(8, 2, 12, 23, 27, 38, 5) trace(pix(12, 23)) end\n"), "1")
LONG_RUN = slap(write("long.lua", "local s = 0\n" + "".join(f"function u{i}(a) local c = a * 2 return c end s = s + u{i}(2)\n" for i in range(4000)) + "print(s)\n"))
NEED_CART_RUN = slap(write("frames-need-a-cart.lua", "print(1)"), "3")
NO_ARG_RUN = slap()
MISSING_RUN = slap(os.path.join(tmp, "missing.lua"))

for path, want, got in LUA:
    want = want.result()
    check(f"system lua runs {path}", want.returncode == 0, want.stderr.decode())
    got = got.result()
    check(
        path,
        got.returncode == 0 and got.stdout == want.stdout,
        f"exit {got.returncode}\nwant {want.stdout[:400]!r}\ngot  {got.stdout[:400]!r}\n{got.stderr.decode()[-600:]}",
    )

r = PICO8_RUN.result()
out = r.stdout.decode().split("\n")
marks = [out.index(f"#{i}") if f"#{i}" in out else len(out) for i in range(len(PICO8))] + [len(out) - 1]
for i, (name, text, want) in enumerate(PICO8):
    got = "".join(line + "\n" for line in out[marks[i] + 1 : marks[i + 1]])
    check(f"pico8 {name}", got == want, f"exit {r.returncode}\nwant {want!r}\ngot  {got!r}\n{r.stderr.decode()[-600:]}")

for (name, text, want), r in zip(ERRORS, ERROR_RUNS):
    r = r.result()
    err = r.stderr.decode()
    check(
        f"error {name}",
        r.returncode == 1 and want in err,
        f"exit {r.returncode}\nwant {want!r}\n{err[-600:]}",
    )

for (name, text, want), r in zip(CARTS, CART_RUNS):
    r = r.result()
    err = r.stderr.decode()
    check(f"cart {name}", r.returncode == 1 and want in err, f"exit {r.returncode}\nwant {want!r}\n{err[-600:]}")
r = FRAMES_RUN.result()
rows = r.stdout.split()
check("cart dump", r.returncode == 0 and len(rows) == 128 and rows[100][:4] == b"0777" and b"7" in rows[0], r.stdout[:300] + r.stderr[-600:])
# A print far below the screen scrolls it and leaves the sprite sheet alone.
r = SCROLL_RUN.result()
check("print scrolls only the screen", r.returncode == 0 and r.stdout.startswith(b"5\n"), r.stdout[:200] + r.stderr[-600:])
check("a character past 127 is 8 wide", r.stdout.startswith(b"5\n12\n"), r.stdout[:200] + r.stderr[-600:])
for r in RETURN_RUNS:
    r = r.result()
    check("a return in the main chunk", r.returncode == 0 and r.stdout.startswith(b"80"), r.stdout[:40] + r.stderr[-600:])
for arg, r in COUNT_RUNS:
    r = r.result()
    check(f"frame count {arg!r}", r.returncode == 1 and b"lua: the frame count must be 1 to 5 digits up to 32767" in r.stderr, r.stderr.decode()[-600:])
# Each tests/pico8 cart draws what zepto8 drew, each tests/tic80 cart what
# TIC-80's core drew: refs.sh in each directory made the .ref files, after the
# frames the cart's "-- frames: N" line names.
def cart_diff(path, w=128, h=128):
    r = CART_DIFFS[path].result()
    ref = os.path.splitext(path)[0] + ".ref"
    if not os.path.exists(ref):
        sys.exit(f"lua: expected the render {ref}, found no file. Likely fix: run {os.path.dirname(path)}/refs.sh")
    want = open(ref, "rb").read().split(b"\n")
    got = r.stdout.split(b"\n")
    if want[: -h - 1] != got[: -h - 1]:
        return r, False, f"printh lines differ: want {want[: -h - 1][:5]} got {got[: -h - 1][:5]}"
    want, got = want[-h - 1 : -1], got[-h - 1 : -1]
    bad = [(y, x) for y in range(min(len(want), len(got))) for x in range(w) if want[y][x : x + 1] != got[y][x : x + 1]]
    same = len(want) == len(got) == h and all(len(row) == w for row in want + got) and not bad
    return r, same, f"{len(bad)} pixels differ, first at (x, y) = {bad[0][::-1] if bad else None}"


for path, (r, same, why) in zip(CARTS_P8, map(cart_diff, CARTS_P8)):
    check(f"{path} matches zepto8", r.returncode == 0 and same, f"exit {r.returncode}: {why}\n{r.stderr.decode()[-600:]}")
for path, (r, same, why) in zip(CARTS_TIC, map(lambda p: cart_diff(p, 240, 136), CARTS_TIC)):
    check(f"{path} matches TIC-80", r.returncode == 0 and same, f"exit {r.returncode}: {why}\n{r.stderr.decode()[-600:]}")
for (name, text, want), r in zip(TIC_ERRORS, TIC_RUNS):
    r = r.result()
    err = r.stderr.decode()
    check(f"tic80 {name}", r.returncode == 1 and want in err, f"exit {r.returncode}\nwant {want!r}\n{err[-600:]}")
# The palette lives in RAM at 0x3FC0 and a poke changes it; trace prints one line per call.
r = TIC_RAM_RUN.result()
check("tic80 palette in RAM", r.returncode == 0 and r.stdout.split(b"\n")[:9] == [b"0.0", b"7", b"28", b"0.0", b"nil", b"7", b"28", b"16.666666666667", b"nil"], r.stdout[:200] + r.stderr[-600:])
r = TIC_TRI_RUN.result()
q = TIC_QUEUE_RUN.result()
check("tic80 queue of next", q.returncode == 0 and q.stdout.startswith(b"40504500 a9b2c3\n"), q.stdout[:100] + q.stderr[-600:])
check("tic80 triangle edge", r.returncode == 0 and r.stdout.startswith(b"5\n"), r.stdout[:200] + r.stderr[-600:])

# A read of the code or of a token copies neither, so a long program compiles in about the time its length takes.
r = LONG_RUN.result()
check("a long program", r.returncode == 0 and r.stdout == b"16000\n", r.stdout[:200] + r.stderr[-600:])

r = NEED_CART_RUN.result()
check("frames need a cart", r.returncode == 1 and b"lua: a frame count needs a .p8 cart" in r.stderr, r.stderr.decode()[-600:])

r = NO_ARG_RUN.result()
check(
    "no argument",
    r.returncode == 1 and b"lua: usage: prog.lua|cart.p8" in r.stderr,
    r.stderr.decode()[-600:],
)
r = MISSING_RUN.result()
check(
    "missing file",
    r.returncode == 1 and b"lua: cannot read" in r.stderr and b"missing.lua: No such file" in r.stderr,
    r.stderr.decode()[-600:],
)

print(f"lua: {count[0]} checks passed")
