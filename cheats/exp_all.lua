-- Everyone in the party gains Exp. Points, not only the ones that fought.
-- Settings: exp_all.percent = 50   how much the others get
local percent = option.percent or 50

on.exp(function(e)
  if not e.fought then
    e.amount = math.max(e.amount, e.full * percent // 100)
  end
end)
