-- More or less money for winning.
-- Settings: prize_money.percent = 200
local percent = option.percent or 200

on.prize_money(function(e)
  if e.won then e.amount = math.min(e.amount * percent // 100, 999999) end
end)
