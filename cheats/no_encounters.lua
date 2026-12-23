-- No wild Pokemon jump out while you walk or surf.
-- Settings: no_encounters.only = walking   or surfing; leave it out for both
on.encounter(function(e)
  local surfing = e.method == method.SURF
  if option.only == nil or (option.only == "surfing") == surfing then
    e.met = false
  end
end)
