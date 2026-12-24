-- The side effects of your moves always happen.
--@ group = Cheats
on.effect_chance(function(e)
  if e.side == side.PLAYER then e.chance = 100 end
end)
