-- More or less Exp. Points from every battle.
-- 100 percent is the game's own amount.
--@ group = Cheats
--@ percent = 200; 0 to 1000 by 10; Exp. Points %
local percent = option.percent or 200

on.exp(function(e)
  e.amount = math.min(e.amount * percent // 100, 1640000)
end)
