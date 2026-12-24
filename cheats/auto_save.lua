-- Saves by itself after a door, once you have walked far enough since the last
-- time. It is the game's one save, so turn on Save Backups too.
--@ group = Modern
--@ steps = 300; 50 to 5000 by 50; Steps between
local walked = 0

on.step(function()
  walked = walked + 1
end)

on.map_enter(function(e)
  if e.warp and walked >= (option.steps or 300) then
    walked = 0
    save_game()
  end
end)
