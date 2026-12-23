-- MAME autoboot script: snapshots at the frames in env TZ_SHOTS (comma list).
-- Optional presses in env TZ_PRESS: "frame:field name:frames,..." (field names as MAME's input list has them).
local shots = {}
for n in string.gmatch(os.getenv("TZ_SHOTS") or "", "%d+") do shots[tonumber(n)] = true end
local last = 0
for n,_ in pairs(shots) do if n > last then last = n end end
local press = {}
for a, name, len in string.gmatch(os.getenv("TZ_PRESS") or "", "(%d+):([^:,]+):(%d+)") do
  press[#press + 1] = { at = tonumber(a), name = name, len = tonumber(len) }
end
local function field(name)
  for _, port in pairs(manager.machine.ioport.ports) do
    for fname, fld in pairs(port.fields) do if fname == name then return fld end end
  end
end
local scr = manager.machine.screens:at(1)
local f = 0
emu.register_frame_done(function()
  local on = {}
  for _, p in ipairs(press) do on[p.name] = on[p.name] or (f >= p.at and f < p.at + p.len) end
  for name, v in pairs(on) do local fld = field(name); if fld then fld:set_value(v and 1 or 0) end end
  if shots[f] then scr:snapshot(string.format("%s_%d.png", os.getenv("TZ_GAME"), f)) end
  if f >= last then manager.machine:exit() end
  f = f + 1
end)
