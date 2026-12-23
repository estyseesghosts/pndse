-- Your Pokemon stop at a level of your choice, Rare Candies included.
-- Settings: level_cap.limit = 50
local limit = option.limit or 50

on.exp(function(e)
  if e.level >= limit then e.amount = 0 end
end)

on.level_up(function(e)
  if e.level > limit then e.allow = false end
end)
