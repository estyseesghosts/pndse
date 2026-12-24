-- The same weather everywhere you go. Dark caves stay dark.
--@ group = Cheats
--@ sky = clear; clear, rain, snow, hail, sandstorm, fog; Sky
local wanted = sky[option.sky or "clear"]

on.weather(function(e)
  e.weather = wanted
end)
