-- Choose which swarm there is on days with one.
-- Settings: pick_swarm.number = 1   from 1 to 20, or 22 in Platinum
on.swarm(function(e)
  e.choice = math.min(math.max(option.number or 1, 1), e.choices)
end)
