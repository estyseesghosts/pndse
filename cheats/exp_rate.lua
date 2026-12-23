-- More or less Exp. Points from every battle.
-- Settings: exp_rate.percent = 200   100 is the game's own amount
local percent = option.percent or 200

on.exp(function(e)
  e.amount = math.min(e.amount * percent // 100, 1640000)
end)
