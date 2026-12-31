-- title: what btn and btnp say of the first player's pad
-- script: lua
-- frames: 60
-- pads: 3:1 4:0 6:9 9:8 10:128 20:0 24:112 25:16 26:20 27:4 28:6 59:0
n = 0
function TIC()
  n = n + 1
  local s = n .. " " .. btn() .. " " .. btnp()
  for i = 0, 9 do s = s .. (btn(i) and "D" or ".") .. (btnp(i) and "P" or ".") end
  for _, r in ipairs {{0, 0}, {1, 1}, {5, 3}, {4, 0}, {-1, 2}, {3, -1}, {2.9, 4.9}} do
    s = s .. " "
    for _, i in ipairs {1, 2, 4, 7, 39} do s = s .. (btnp(i, r[1], r[2]) and "P" or ".") end
  end
  trace(s .. (btnp("2") and "P" or ".") .. (btn(-30.5) and "D" or "."))
end
