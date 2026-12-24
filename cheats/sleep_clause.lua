-- Neither side can put a second Pokemon of the other's to sleep.
--@ group = Challenge
on.status(function(e)
  if e.status == status.SLEEP and e.side ~= e.target and e.already > 0 then
    e.refuse = true
  end
end)
