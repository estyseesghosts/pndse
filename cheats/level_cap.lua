-- Your Pokemon stop at a level of your choice, Rare Candies included.
--@ group = Challenge
--@ limit = 50; 1 to 100; Level
local limit = option.limit or 50

on.exp(function(e)
  if e.level >= limit then e.amount = 0 end
end)

on.level_up(function(e)
  if e.level > limit then e.allow = false end
end)
