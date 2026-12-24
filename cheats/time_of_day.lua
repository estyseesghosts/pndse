-- It is always the same hour for wild Pokemon, evolutions and people. The clock
-- itself is left alone.
--@ group = Cheats
--@ hour = 21; 0 to 23; Hour
local wanted = math.min(math.max(option.hour or 21, 0), 23)

on.hour(function(e)
  e.hour = wanted
end)
