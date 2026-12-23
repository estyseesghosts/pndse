-- Your Pokemon stop at the level of the next Gym Leader's strongest one, Rare
-- Candies included. After the last Johto or Sinnoh Badge it is the Champion's.
-- Settings: leader_cap.extra = 0 (this many levels above that)
local caps = {13, 17, 19, 25, 31, 35, 35, 41, 50, 53, 54, 54, 55, 56, 59, 60, 100}
if game.id == "platinum" then
  caps = {14, 22, 26, 32, 37, 41, 44, 50, 62}
end

local function limit()
  return (caps[badges() + 1] or 100) + (option.extra or 0)
end

on.exp(function(e)
  if e.level >= limit() then e.amount = 0 end
end)

on.level_up(function(e)
  if e.level > limit() then e.allow = false end
end)
