-- More or less money for winning.
--@ group = Cheats
--@ percent = 200; 0 to 1000 by 50; Money %
local percent = option.percent or 200

on.prize_money(function(e)
  if e.won then e.amount = math.min(e.amount * percent // 100, 999999) end
end)
