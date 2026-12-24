-- Everyone in the party gains Exp. Points, not only the ones that fought.
--@ group = Modern
--@ percent = 50; 0 to 100 by 5; Others get %
local percent = option.percent or 50

on.exp(function(e)
  if not e.fought then
    e.amount = math.max(e.amount, e.full * percent // 100)
  end
end)
