-- Eggs hatch sooner. The game counts 255 steps to each cycle of an Egg.
--@ group = Speed
--@ steps = 25; 1 to 255 by 5; Steps per cycle
local steps = math.min(math.max(option.steps or 25, 1), 255)

on.egg_cycle(function(e)
  e.steps = steps
end)
