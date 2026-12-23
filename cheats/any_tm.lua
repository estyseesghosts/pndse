-- Every Pokemon can learn every TM.
-- Settings: any_tm.hms = on   HMs too
on.tm_check(function(e)
  if not e.hm or option.hms ~= false then e.can = true end
end)
