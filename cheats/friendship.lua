-- Pokemon take to you faster, and never hold a grudge.
--@ group = Cheats
--@ percent = 300; 0 to 1000 by 50; Friendship %
local percent = option.percent or 300

on.friendship(function(e)
  e.amount = math.min(math.max(e.amount, 0) * percent // 100, 255)
end)
