pico-8 cartridge // http://www.pico-8.com
version 42
__lua__
-- frames: 3
-- printh, and the words that change state
function _init() srand(1) end
function _update60() end
function _draw()
  -- a cursor near the end of a byte: a print at a place wraps it, and one without scrolls the screen
  print("a", 5, 251) local cx, cy = cursor() printh(cx .. " " .. cy)
  cursor(5, 250) print("a") print("b") cx, cy = cursor() printh(cx .. " " .. cy)
  cls(0) cursor(0, 0)
  n = (n or 0) + 1 printh(n .. " " .. tostr(n / 3))
  mset(1, 0, 2) sset(3, 3, 9) fset(1, 3, true) fset(2, 1)
  cursor(90, 2) print(sget(3, 3) .. sub("hello", 2, 3) .. chr(65) .. ord("A") .. tonum("12"))
  print(mget(1, 0) .. " " .. fget(1) .. " " .. fget(2), 2, 20, 7)
  pal({[1] = 8, [2] = 9}) rectfill(0, 30, 10, 40, 1) rectfill(12, 30, 20, 40, 2) pal()
  ?"question"
  map(0, 0, 40, 40, 4, 4)
  -- a clip off the left edge, what clip() gives back
  clip(10, 90, 30, 25) local x, y, w, h = clip(-5, 93, 2, 9) printh(x .. " " .. y .. " " .. w .. " " .. h)
  rectfill(0, 80, 127, 127, 3) clip(-9, 60, 20, 5) rectfill(0, 50, 127, 70, 4) clip()
  sset(8, 8, 7) sset(8, 9, 6) sset(9, 9, 12)
  sspr(8, 8, 8, 8, 60, 60, 8, -8, false, true) sspr(8, 8, 8, 8, 80, 60, -8, 8, true) sspr(8, 8, 8, 8, 100, 60, -8, -8, true, true)
  palt(0, false) palt(7, true) pal() rectfill(60, 80, 70, 90, 3) spr(17, 60, 80)
  palt(6, true) pal(6, 8) pal(7, 14) spr(17, 64, 80) pal()
  printh(tostr(atan2(-1, 0.3), 1) .. tostr(atan2(-3, -5), 1) .. tostr(atan2(-0.7, 0), 1))
end
