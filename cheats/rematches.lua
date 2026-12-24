-- Trainers you have beaten want to battle again, once each time you walk in
-- through a door or come back from one.
--@ group = Cheats
local fought = {}

on.trainer_sees(function(e)
  if fought[e.trainer] then
    e.battle = not e.beaten
    return
  end
  fought[e.trainer] = true
  e.battle = true
end)

on.map_enter(function(e)
  if e.warp then fought = {} end
end)
