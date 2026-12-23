-- More, fewer or no effort values from battles.
-- Settings: ev_rate.percent = 200   0 gives none
local percent = option.percent or 200

on.ev_gain(function(e)
  e.amount = math.min(e.amount * percent // 100, 255)
end)
