-- Shiny wild Pokemon more often. The game's own odds are 1 in 8192.
-- One in 1 makes every one shiny.
--@ group = Cheats
--@ one_in = 512; 1 to 8192 by 10; One in
local one_in = math.max(option.one_in or 512, 1)

on.wild_made(function(e)
  if roll(one_in) == 1 then e.shiny = true end
end)
