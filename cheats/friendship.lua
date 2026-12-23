-- Pokemon take to you faster, and never hold a grudge.
-- Settings: friendship.percent = 300
local percent = option.percent or 300

on.friendship(function(e)
  e.amount = math.min(math.max(e.amount, 0) * percent // 100, 255)
end)
