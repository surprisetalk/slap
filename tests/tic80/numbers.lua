-- title: Lua 5.3's numbers and library
-- script: lua
-- frames: 2

local function all(name, r)
  local line = name .. ":"
  for i = 1, r.n do line = line .. " " .. tostring(r[i]) end
  trace(line)
end

local function numbers()
  all("literals", table.pack(1, 1.0, 1e3, 0x10, 0x1p4, 0xA.8, .5, 5e-324, 9223372036854775807, 9223372036854775808, 0xffffffffffffffff, 1e15, 1e100, 123456.789e3))
  all("divide", table.pack(7 / 2, 4 / 2, 7 // 2, 7.0 // 2, -7 // 2, -7 % 3, 7 % -3, -7.5 % 2, 5.3 % math.huge, -5.3 % math.huge, 1 // 0.0, -1 // 0.0))
  all("wrap", table.pack(math.maxinteger + 1 == math.mininteger, math.mininteger // -1, math.mininteger % -1, math.maxinteger * 2, math.maxinteger + 1.0))
  all("power", table.pack(2 ^ 10, 2 ^ 0.5, 2 ^ -1, (-8) ^ 3, -2 ^ 2, 10 ^ 22))
  all("bits", table.pack(5 & 3, 5 | 3, 5 ~ 3, ~0, 1 << 63, 1 << 64, -1 >> 1, 1 >> -4, 3.0 & 1, "0x1F" | 0))
  all("texts", table.pack("10" + 1, "0x10" * 1, " 3.5 " - 1, 1 .. 2, 1.5 .. "", -0.0 .. "", 2 ^ 53 .. "", 10 // "3"))
  all("compare", table.pack(1 == 1.0, 2 ^ 53 == 2 ^ 53 + 1, (1 << 53) + 1 == 2 ^ 53, math.maxinteger < 2 ^ 63, math.maxinteger + 0.0 == 2 ^ 63, math.mininteger <= -2 ^ 63, "a" < "b", "Z" < "a", 1 < 1.5, "10" == 10))
  local nan = 0 / 0
  all("nan and inf", table.pack(nan, -nan, nan == nan, nan < 1, nan >= 1, 1 / 0, -1 / 0, math.huge // 1, math.max(1, 2.5), math.min(3, -math.huge)))
  local t = {}
  t[1.0] = "one" t[2] = "two" t[2 ^ 53] = "far" t[1.5] = "half"
  all("keys", table.pack(t[1], t[2.0], t[1 << 53], t[1.5], #t))
  local out = ""
  for i = math.maxinteger - 2, math.maxinteger - 1 do out = out .. i .. " " end
  for i = 1, 2, 0.5 do out = out .. i .. " " end
  for i = 3, 1.5, -1 do out = out .. i .. " " end
  for i = 1.0, 2 do out = out .. i .. " " end
  for i = 1, -math.huge do out = out .. "never" end
  trace("for: " .. out)
end

local function maths()
  all("round", table.pack(math.floor(-1.5), math.ceil(-1.5), math.floor(1e300), math.abs(math.mininteger), math.abs(-0.5), math.fmod(-7, 3), math.fmod(-7.5, 2), math.modf(-3.75)))
  all("types", table.pack(math.type(1), math.type(1.0), math.type("1"), math.tointeger(3.0), math.tointeger(3.5), math.tointeger("8"), math.ult(1, -1)))
  local line = "libm:"
  for i, x in ipairs({math.sin(1), math.cos(1e5), math.tan(0.5), math.asin(0.5), math.acos(-1), math.atan(1, -2), math.exp(1), math.log(10), math.log(8, 2), math.log(1000, 10), math.sqrt(2), math.deg(math.pi), math.rad(90)}) do line = line .. string.format(" %.12g", x) end
  trace(line)
  math.randomseed(7)
  local good = true
  for i = 1, 200 do
    local a, b, c = math.random(), math.random(6), math.random(-2, 2)
    good = good and a >= 0 and a < 1 and b >= 1 and b <= 6 and c >= -2 and c <= 2 and math.type(b) == "integer"
  end
  trace(good)
end

local function strings()
  local s = "hello world from Lua"
  all("find", table.pack(s:find("o w"), s:find("(o)(r)"), s:find("l+", -3), s:find(".", 1, true), ("a.b"):find(".", 1, true), s:find("")))
  all("match", table.pack(s:match("^(%w+)"), s:match("(%a+) (%a+)$"), s:match("()ll()"), ("key = 12"):match("(%w+)%s*=%s*(%d+)"), ("[[x]]"):match("%b[]"), ("THE (quick) fox"):find("%f[%a]%a+", 5)))
  all("gsub", table.pack(s:gsub("o", "0", 1), s:gsub("%w+", "<%0>"), s:gsub("(%w+) (%w+)", "%2 %1"), ("$x-$y"):gsub("%$(%w)", {x = 7}), ("abc"):gsub("", "-"), ("abc"):gsub("%w", function(c) if c ~= "b" then return c:upper() end end)))
  local words = ""
  for w, at in s:gmatch("(%a)%a*()") do words = words .. w .. at .. "," end
  trace("gmatch: " .. words)
  all("cut", table.pack(s:sub(-3), s:sub(2, 4), s:sub(5, 1), s:byte(1, 3), string.char(76, 117, 97), ("ab"):rep(3, "-"), ("abc"):reverse(), s:upper():lower() == s:lower(), #s, s:len()))
  all("format", table.pack(string.format("%5d|%-5d|%05d|%+d|% d", 42, 42, 42, 42, 42), string.format("%x %X %#x %o %c", 255, 255, 255, 8, 65), string.format("%.3f %10.2f %e %g %g %G", 1 / 3, 2.5, 12345.678, 1e20, 0.1, 1e-10), string.format("%s %10s %-5s| %.2s %q %%", nil, "right", "l", "cut", 'a "b"\n'), string.format("%i %u", 3.0, 7)))
  all("tonumber", table.pack(tonumber("0x1p-1"), tonumber(" 12 "), tonumber("1e1"), tonumber("12a"), tonumber(""), tonumber("ff", 16), tonumber("-zz", 36), tonumber("8", 8), tonumber("1 2")))
end

local function tables()
  local t = {5, 2, 8.5, 1, 9, 3}
  table.sort(t)
  trace("sort: " .. table.concat(t, " "))
  table.sort(t, function(a, b) return a > b end)
  table.insert(t, 7)
  table.insert(t, 1, "first")
  all("remove", table.pack(table.remove(t), table.remove(t, 2), table.concat(t, ",", 2, 4), #t))
  all("unpack", table.pack(table.unpack({1, 2, 3}, 2), table.unpack({1, nil, 3}, 1, 3)))
  all("move", table.pack(table.concat(table.move({1, 2, 3}, 1, 3, 2), ",")))
  all("select", table.pack(select("#", nil, nil), select(-1, 1, 2, 3), select(2, "a", "b", "c")))
  all("raw", table.pack(rawequal(t, t), rawlen({1, 2}), rawget(t, 1), rawset(t, 1, 4) == t, t[1], assert(1, "no"), type(math.pi), unpack))
end

-- a cart's globals do not reach into the library
local function own_names()
  local was = {type, error, table, string, math, mget, spr}
  local move, sort, cat, format, modf = table.move, table.sort, table.concat, string.format, math.modf
  type, error, table, mget, spr, string, math = "enemy", nil, {1, 2}, 1, 2, nil, nil
  local n, u = {3, 1, 2}, {}
  sort(n)
  for w in ("a bc d"):gmatch("%a+") do u[#u + 1] = w end
  local line = format("%s %s %s", ("abc"):gsub("b", "x"), cat(n, "-"), cat(move(u, 1, 3, 2), ","))
  local f = ("a-b"):gsub("(%a)", "<%1%%>")
  local whole, part = modf(-2.5)
  map(0, 0, 2, 2, 200, 100) map(0, 0, 2, 2, 200, 100, -1, 1, function(id) return id + 1, 1 end)
  type, error, table, string, math, mget, spr = was[1], was[2], was[3], was[4], was[5], was[6], was[7]
  trace("own names: " .. line .. " " .. f .. " " .. whole .. " " .. part)
end

local function corners()
  all("zero", table.pack(("a\0b"):find("%z"), ("abc"):gsub("%f[%z]", "|"), ("a\0b"):gsub("%Z", "."):byte(1, -1)))
  all("count", table.pack(("aaaa"):gsub("a", "b", "2"), ("aaaa"):gsub("a", "b", 3.0), ("aaaa"):gsub("a", "b", -1)))
  local nils = table.pack(nil, nil, 3)
  all("gaps", table.pack(#{nil, nil, 3}, #{nil, nil, nil, 4}, #nils, #{1, nil, 3}, #{nil, nil}, #{table.unpack({nil, nil, 7}, 1, 3)}, #{nil, n = 1, nil, 3; 4}))
  all("compat", table.pack(math.atan2(1, 0) == math.pi / 2, math.log10(1000), math.log10(0.01), _VERSION))
  all("empty", table.pack(table.concat({}, ","), table.concat({1, 2}, ",", 3), table.concat({1, 2}, ",", 2, math.mininteger), table.concat({1, 2, 3}, ",", 3, 3)))
  all("deep", table.pack((("ab"):rep(50)):match("^" .. ("a?b?"):rep(40)) == ("ab"):rep(40), ("a"):rep(300):find(("a"):rep(300) .. "$")))
end

-- what has no place in an s32 is its least number, and a corner at inf takes the triangle with it
local function far()
  local inf, nan = math.huge, 0 / 0
  tri(0, 0, inf, 0, 5, 5, 1) tri(nan, 0, 30, 10, 5, 25, 2) tri(0, 0, 1e10, 0, 0, 1e10, 3) tri(-inf, 40, 20, 40, 20, 60, 4)
  tri(-1e5, 60, 30, 60, 30, 90, 5) tri(-1e300, 90, 30, 90, 30, 99, 6) tri(5, nan, 30, 100, 40, 130, 7) tri(0, 0, -2e9, 90, 20, 120, 8)
  line(0, 5, inf, 5, 9) line(-inf, 50, 50, 50, 10) line(nan, 0, 9, 9, 11) line(1e30, 0, -1e30, 70, 12) line(100, -1e300, 101, 1e300, 13)
  rect(nan, 110, 5, 5, 3) rect(1e10, 0, 9, 9, 4) circ(inf, 5, 5, 6)
  spr(1, 200, 20, 0, 1, 0, 0, 1000, 3) spr(1, 200, -7900, 0, 1, 0, 1, 1000, 2) spr(2, -7990, 60, 0, 2, 3, 2, 1000, 2) spr(1, 0, 0, -1, 0, 0, 0, 9, 9)
  map(0, 0, 3000, 2, -23000, 128) map(1, 1, 2, 3000, 232, -23000)
end

local t = 0
function TIC()
  cls(1)
  if t == 0 then numbers() maths() strings() tables() corners() own_names() else far() end
  -- the words that draw cut a float toward zero
  for i = 0, 40 do
    local a = i / 40 * 2 * math.pi
    line(120, 68, 120 + 60 * math.cos(a), 68 + 60 * math.sin(a), i % 15 + 1)
  end
  rect(-0.9, -0.9, 7 // 2, 7 / 2, 12)
  circ(30.99, 30.5, 2 ^ 3, 1e1)
  print(string.format("%.2f", 10 / 3), 2.7, 120.2, 4)
  trace(string.format("%.6f", time()))
  t = t + 1
end
-- <TILES>
-- 000:0000000005af49e38d27c16b05af49e38d27c16b05af49e38d27c16b00000000
-- 001:333333337c16b05af49e38d27c16b05af49e38d27c16b05af49e38d200000000
-- 002:66666666e38d27c16b05af49e38d27c16b05af49e38d27c16b05af4900000000
-- 003:999999995af49e38d27c16b05af49e38d27c16b05af49e38d27c16b000000000
-- </TILES>
-- <MAP>
-- 000:001020300010203000102030001020300010203000102030001020300010203000102030001020300010203000102030001020300010203000102030001020300010203000102030001020300010203000102030001020300010203000102030001020300010203000102030001020300010203000102030001020300010203000102030001020300010203000102030001020300010203000102030001020300010203000102030001020300010203000102030001020300010203000102030001020300010203000102030001020300010203000102030001020300010203000102030001020300010203000102030
-- 001:102030001020300010203000102030001020300010203000102030001020300010203000102030001020300010203000102030001020300010203000102030001020300010203000102030001020300010203000102030001020300010203000102030001020300010203000102030001020300010203000102030001020300010203000102030001020300010203000102030001020300010203000102030001020300010203000102030001020300010203000102030001020300010203000102030001020300010203000102030001020300010203000102030001020300010203000102030001020300010203000
-- </MAP>
