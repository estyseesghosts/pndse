-- Saves by itself after a door, once you have walked far enough since the last
-- time. It is the game's one save, so turn save_backups on too.
-- Settings: auto_save.steps = 300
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
