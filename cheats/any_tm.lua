-- Every Pokemon can learn every TM.
--@ group = Cheats
--@ hms = on; on or off; HMs too
on.tm_check(function(e)
  if not e.hm or option.hms ~= false then e.can = true end
end)
