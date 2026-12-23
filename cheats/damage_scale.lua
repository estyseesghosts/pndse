-- Deal or take more damage, for an easier or a harder game.
-- Settings: damage_scale.dealt = 100   percent of the damage you do
--           damage_scale.taken = 100   percent of the damage done to you
local dealt = option.dealt or 100
local taken = option.taken or 100

on.damage(function(e)
  if e.side == side.FOE and e.target ~= side.FOE then
    e.amount = math.min(math.max(e.amount * taken // 100, 1), 9999)
  elseif e.side ~= side.FOE and e.target == side.FOE then
    e.amount = math.min(math.max(e.amount * dealt // 100, 1), 9999)
  end
end)
