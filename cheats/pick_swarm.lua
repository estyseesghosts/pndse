-- Choose which swarm there is on days with one.
-- There are 20 of them, and 22 in Platinum.
--@ group = Cheats
--@ number = 1; 1 to 22; Swarm
on.swarm(function(e)
  e.choice = math.min(math.max(option.number or 1, 1), e.choices)
end)
