-- Your moves use no PP.
--@ group = Cheats
on.pp_spend(function(e)
  if e.side == side.PLAYER then e.amount = 0 end
end)
