-- No wild Pokemon jump out while you walk or surf.
--@ group = Cheats
--@ only = both; both, walking, surfing; While
on.encounter(function(e)
  local surfing = e.method == method.SURF
  local only = option.only or "both"
  if only == "both" or (only == "surfing") == surfing then
    e.met = false
  end
end)
