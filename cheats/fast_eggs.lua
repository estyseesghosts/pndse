-- Eggs hatch sooner. The game counts 255 steps to each cycle of an Egg.
-- Settings: fast_eggs.steps = 25
local steps = math.min(math.max(option.steps or 25, 1), 255)

on.egg_cycle(function(e)
  e.steps = steps
end)
