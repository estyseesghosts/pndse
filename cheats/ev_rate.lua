-- More, fewer or no effort values from battles.
-- 0 percent gives none.
--@ group = Cheats
--@ percent = 200; 0 to 1000 by 50; EVs %
local percent = option.percent or 200

on.ev_gain(function(e)
  e.amount = math.min(e.amount * percent // 100, 255)
end)
