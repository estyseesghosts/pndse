-- The type chart turned around: what was weak is strong, and nothing is immune.
--@ group = Challenge
on.type_matchup(function(e)
  if e.percent > 100 then
    e.percent = 50
  elseif e.percent < 100 then
    e.percent = 200
  end
end)
